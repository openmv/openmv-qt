/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2025-2026 OpenMV, LLC.
 *
 * The old (v1) serial bootloader, in memory.
 *
 * Its commands are a 32-bit little-endian opcode followed by arguments, one command to a USB
 * packet; here, one to each chunk the host writes. In "fast mode" the host ends an erase with a
 * QUERY opcode in the same packet, to get an answer it can wait for; that is answered too.
 */

#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QByteArrayView>
#include <QtCore/QList>

#include <cstdint>

class FakeV1Bootloader
{
public:
    enum : uint32_t {
        START = 0xABCD0001, RESET = 0xABCD0002, ERASE = 0xABCD0004, WRITE = 0xABCD0008,
        QUERY = 0xABCD0010, QSPIF_ERASE = 0xABCD1004, QSPIF_WRITE = 0xABCD1008,
        QSPIF_LAYOUT = 0xABCD1010, QSPIF_MEMTEST = 0xABCD1020,
    };

    // What the bootloader reports.
    uint32_t version = 0xABCD0002;
    uint32_t flashSectors[3] = {1, 4, 11};      // all_start, start, last
    uint32_t qspifLayout[3] = {0, 256, 4096};   // start block, block count, block size
    bool memtestPasses = true;

    // What the host did.
    bool resetRequested = false;
    QList<uint32_t> erased, qspifErased;
    QByteArray written, qspifWritten;
    QList<uint32_t> opcodes;
    QList<qsizetype> packetSizes;

    bool silent = false; // the bootloader has gone away
    int holdStarts = 0;  // this many STARTs go unanswered, until one that is: then all are answered

    QByteArray feed(QByteArrayView in)
    {
        if (silent || in.size() < 4) {
            return QByteArray();
        }
        const uint32_t opcode = le32(in.data());
        opcodes.append(opcode);
        packetSizes.append(in.size());
        // The QUERY the host appends in fast mode, when the packet is longer than the command.
        const bool trailingQuery = (in.size() >= 12) && (opcode != QUERY)
                                && (le32(in.data() + in.size() - 4) == QUERY);
        QByteArray out;

        switch (opcode) {
        case START:
            if (holdStarts > 0) {
                --holdStarts;
                ++m_heldStarts;
                break;
            }
            for (; m_heldStarts > 0; --m_heldStarts) {
                put32(out, version);
            }
            put32(out, version);
            break;
        case RESET:
            resetRequested = true;
            break;
        case ERASE:
            erased.append(le32(in.data() + 4));
            break;
        case QSPIF_ERASE:
            qspifErased.append(le32(in.data() + 4));
            break;
        case WRITE:
            written.append(in.data() + 4, in.size() - 4 - (trailingQuery ? 4 : 0));
            break;
        case QSPIF_WRITE:
            qspifWritten.append(in.data() + 4, in.size() - 4 - (trailingQuery ? 4 : 0));
            break;
        case QUERY:
            for (uint32_t v : flashSectors) {
                put32(out, v);
            }
            break;
        case QSPIF_LAYOUT:
            for (uint32_t v : qspifLayout) {
                put32(out, v);
            }
            break;
        case QSPIF_MEMTEST:
            put32(out, memtestPasses ? 1 : 0);
            break;
        default:
            break;
        }

        if (trailingQuery) {
            for (uint32_t v : flashSectors) {
                put32(out, v);
            }
        }
        return out;
    }

private:
    int m_heldStarts = 0;

    static uint32_t le32(const char *p)
    {
        return uint32_t(uint8_t(p[0])) | (uint32_t(uint8_t(p[1])) << 8)
             | (uint32_t(uint8_t(p[2])) << 16) | (uint32_t(uint8_t(p[3])) << 24);
    }

    static void put32(QByteArray &b, uint32_t v)
    {
        for (int i = 0; i < 4; ++i) {
            b.append(char((v >> (8 * i)) & 0xFF));
        }
    }
};
