/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2025-2026 OpenMV, LLC.
 */

#include "fakev1device.h"

#include <utility>

namespace {

// Opcodes (v1/omv_v1_constants.h has the host's copy).
enum : uint8_t {
    CMD = 0x30,
    FW_VERSION = 0x80, FRAME_SIZE = 0x81, FRAME_DUMP = 0x82, ARCH_STR = 0x83, LEARN_MTU = 0x84,
    SCRIPT_EXEC = 0x05, SCRIPT_STOP = 0x06, SCRIPT_RUNNING = 0x87,
    TEMPLATE_SAVE = 0x08, DESCRIPTOR_SAVE = 0x09,
    ATTR_READ = 0x8A, ATTR_READ_2 = 0xCA, ATTR_WRITE = 0x0B,
    SYS_RESET = 0x0C, FB_ENABLE = 0x0D, SYS_RESET_TO_BL = 0x0E,
    TX_BUF_LEN = 0x8E, TX_BUF = 0x8F, SENSOR_ID = 0x90, TX_INPUT = 0x11, TIME_INPUT = 0x12,
    GET_STATE = 0x93, PROFILE_SIZE = 0x94, PROFILE_DUMP = 0x95,
};

enum : uint32_t {
    STATE_SCRIPT = 1 << 0, STATE_TEXT = 1 << 1, STATE_FRAME = 1 << 2, STATE_PROFILE = 1 << 3,
    STATE_HAS_PMU = 1 << 5,
};

uint32_t le32(const char *p)
{
    return uint32_t(uint8_t(p[0])) | (uint32_t(uint8_t(p[1])) << 8)
         | (uint32_t(uint8_t(p[2])) << 16) | (uint32_t(uint8_t(p[3])) << 24);
}

void put32(QByteArray &b, uint32_t v)
{
    for (int i = 0; i < 4; ++i) {
        b.append(char((v >> (8 * i)) & 0xFF));
    }
}

// The oldest command forms carry their arguments after the header in the same USB packet,
// with a length of zero: how many argument bytes follow, for those.
int inlineArgumentBytes(uint8_t opcode, uint32_t length)
{
    if (opcode == ATTR_READ) {
        return 2;                       // the attribute
    }
    if (opcode == ATTR_WRITE && length == 0) {
        return 4;                       // the attribute and its value
    }
    if (opcode == FB_ENABLE && length == 0) {
        return 2;                       // on or off
    }
    return 0;
}

} // namespace

void FakeV1Device::setFrame(uint32_t w, uint32_t h, uint32_t bppOrSize, const QByteArray &bytes)
{
    m_frameW = w;
    m_frameH = h;
    m_frameBpp = bppOrSize;
    m_frame = bytes;
    m_frameOffset = 0;
}

QByteArray FakeV1Device::feed(QByteArrayView in)
{
    if (silent) {
        return QByteArray();
    }
    m_in.append(in.data(), in.size());
    QByteArray out;

    for (;;) {
        // A write's payload, once it has all arrived.
        if (m_hasPending) {
            if (m_in.size() < qsizetype(m_pendingLength)) {
                break;
            }
            write(m_pendingWrite, m_in.left(m_pendingLength));
            m_in.remove(0, m_pendingLength);
            m_hasPending = false;
            continue;
        }

        if (m_in.size() < 6) {
            break;
        }
        if (uint8_t(m_in.at(0)) != CMD) {
            m_in.remove(0, 6); // not a command: skipped, six bytes at a time
            continue;
        }

        const uint8_t opcode = uint8_t(m_in.at(1));
        const uint32_t length = le32(m_in.constData() + 2);
        const int inlineBytes = inlineArgumentBytes(opcode, length);
        if (m_in.size() < 6 + inlineBytes) {
            break;
        }
        const QByteArray inlineArguments = m_in.mid(6, inlineBytes);
        m_in.remove(0, 6 + inlineBytes);
        opcodes.append(opcode);

        if (opcode == silenceOn && silenceOn) {
            silent = true;
            return out;
        }

        if (opcode & 0x80) {
            // A read. (ATTR_READ's attribute came inline; ATTR_READ_2's comes as a payload.)
            if (opcode == ATTR_READ) {
                out.append(char(attributes.value(uint8_t(inlineArguments.at(0)), 0)));
            } else if (opcode == ATTR_READ_2) {
                m_pendingWrite = opcode;
                m_pendingLength = length;
                m_hasPending = true;
            } else {
                lastReadLength = length;
                QByteArray reply = read(opcode, length);
                if (shortReplies > 0 && !reply.isEmpty()) {
                    --shortReplies;
                    reply.chop(1);
                }
                out.append(reply);
            }
        } else if (inlineBytes) {
            write(opcode, inlineArguments);
        } else if (length) {
            m_pendingWrite = opcode;
            m_pendingLength = length;
            m_hasPending = true;
        } else {
            write(opcode, QByteArray());
        }
    }

    // ATTR_READ_2 answers once its payload (the attribute) has arrived.
    return out + std::exchange(m_readReply, QByteArray());
}

QByteArray FakeV1Device::read(uint8_t opcode, uint32_t length)
{
    QByteArray r;

    switch (opcode) {
    case FW_VERSION:
        put32(r, firmwareVersion[0]);
        put32(r, firmwareVersion[1]);
        put32(r, firmwareVersion[2]);
        break;

    case ARCH_STR:
        r = archString;
        break;

    case SCRIPT_RUNNING:
        put32(r, running ? 1 : 0);
        break;

    case SENSOR_ID:
        put32(r, sensorId);
        break;

    case LEARN_MTU:
        if (int(length) > maxLearnMtu) {
            return QByteArray(); // more than the link carries in one go: nothing comes back
        }
        break;

    case FRAME_SIZE:
        put32(r, m_frame.isEmpty() ? 0 : m_frameW);
        put32(r, m_frame.isEmpty() ? 0 : m_frameH);
        put32(r, m_frame.isEmpty() ? 0 : m_frameBpp);
        m_frameOffset = 0;
        break;

    case FRAME_DUMP:
        r = m_frame.mid(m_frameOffset, length);
        m_frameOffset += r.size();
        if (m_frameOffset >= m_frame.size()) {
            m_frame.clear(); // read out: the next frame is whatever the test sets next
        }
        break;

    case TX_BUF_LEN:
        put32(r, uint32_t(text.size()));
        break;

    case TX_BUF:
        r = text.left(length);
        text.remove(0, r.size());
        break;

    case GET_STATE: {
        // Flags, the frame's size, then as much print output as fits, NUL-terminated.
        const qsizetype room = qsizetype(length) - 16 - 1;
        const QByteArray out = text.left(qMax<qsizetype>(0, room));
        text.remove(0, out.size());
        uint32_t flags = (running ? STATE_SCRIPT : 0) | (out.isEmpty() ? 0 : STATE_TEXT)
                       | (m_frame.isEmpty() ? 0 : STATE_FRAME) | (profilerEnabled ? STATE_PROFILE : 0)
                       | (hasPmu ? STATE_HAS_PMU : 0);
        put32(r, flags);
        put32(r, m_frameW);
        put32(r, m_frameH);
        put32(r, m_frameBpp);
        r.append(out);
        m_frameOffset = 0;
        break;
    }

    case PROFILE_SIZE:
        put32(r, profileRecordCount);
        put32(r, profileRecordSize);
        put32(r, profileEventCount);
        break;

    case PROFILE_DUMP:
        r = profileRecords;
        break;

    default:
        break; // anything unknown: zeros
    }

    // A read is answered with exactly the length asked for.
    r.truncate(length);
    r.append(QByteArray(qsizetype(length) - r.size(), '\0'));
    return r;
}

void FakeV1Device::write(uint8_t opcode, const QByteArray &payload)
{
    writes.append(qMakePair(opcode, payload));

    switch (opcode) {
    case SCRIPT_EXEC:
        scripts.append(payload);
        running = true;
        break;

    case SCRIPT_STOP:
        running = false;
        ++stops;
        break;

    case ATTR_READ_2:
        put32(m_readReply, attributes.value(uint8_t(payload.at(0)), 0)); // this form answers with 4 bytes
        break;

    case ATTR_WRITE:
        // Inline: two 16-bit values. As a payload: two 32-bit values.
        if (payload.size() == 4) {
            attributes[uint8_t(payload.at(0))] = uint8_t(payload.at(2));
        } else if (payload.size() == 8) {
            attributes[uint8_t(payload.at(0))] = uint8_t(payload.at(4));
        }
        break;

    case FB_ENABLE:
        frameBufferEnabled = !payload.isEmpty() && payload.at(0);
        break;

    case SYS_RESET:
        resetRequested = true;
        break;

    case SYS_RESET_TO_BL:
        // (Also the opcode of the long-unused JPEG_ENABLE; with no payload it is the reset.)
        resetRequested = true;
        resetToBootloader = true;
        break;

    case TX_INPUT:
        terminalInput.append(payload);
        break;

    default:
        break; // TIME_INPUT, TEMPLATE_SAVE, DESCRIPTOR_SAVE, profiler writes: recorded in writes
    }
}
