/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2025-2026 OpenMV, LLC.
 *
 * A camera speaking the old (v1) debug protocol, in memory.
 *
 * The protocol is commands of six bytes: 0x30, an opcode, and a 32-bit little-endian length.
 * An opcode with its top bit set is a read -- the camera answers with exactly that many bytes
 * -- and any other is a write, followed by that many bytes of payload. There is no framing,
 * checksum or acknowledgement; the host knows how long each answer is.
 *
 * Like the firmware's TinyUSB build, this reads six bytes at a time and skips any that don't
 * start a command, which is what lets the host's v1/v2 probe (a v1 command with a v2 packet
 * behind it) work on a v1 camera.
 */

#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QByteArrayView>
#include <QtCore/QList>
#include <QtCore/QMap>
#include <QtCore/QPair>

#include <cstdint>

class FakeV1Device
{
public:
    // Host bytes in, camera bytes out.
    QByteArray feed(QByteArrayView in);

    // What the camera reports.
    uint32_t firmwareVersion[3] = {4, 5, 9};
    QByteArray archString = "OMV4 H7 PRO 1024 [H7:3e003c001651303137353431]";
    uint32_t sensorId = 0x7725;
    QMap<uint8_t, uint8_t> attributes;  // sensor attribute -> value

    // State the host drives or reads.
    bool running = false;
    QList<QByteArray> scripts;           // every script executed
    int stops = 0;
    bool frameBufferEnabled = false;
    bool resetRequested = false;
    bool resetToBootloader = false;
    QByteArray text;                     // waiting to be read as print output
    QByteArray terminalInput;            // TX_INPUT payloads
    QList<QPair<uint8_t, QByteArray>> writes; // every write command and its payload, in order
    QList<uint8_t> opcodes;              // every command, in order
    uint32_t lastReadLength = 0;         // how many bytes the last read asked for

    // The frame waiting to be read: its size as the camera reports it, and its bytes.
    void setFrame(uint32_t w, uint32_t h, uint32_t bppOrSize, const QByteArray &bytes);
    bool hasFrame() const { return !m_frame.isEmpty(); }

    // Faults.
    bool silent = false;                 // the camera has gone away
    uint8_t silenceOn = 0;               // ...on receiving this opcode
    int shortReplies = 0;                // a read is answered one byte short
    int maxLearnMtu = 4096;              // LEARN_MTU reads longer than this get no answer

    // GET_STATE's reply length: 64 on full-speed USB, 512 on high-speed (variable-size firmware).
    int getStateLen = 64;
    bool profilerEnabled = false;
    bool hasPmu = false;

    // The profiler's records, as PROFILE_SIZE describes them and PROFILE_DUMP returns them.
    uint32_t profileRecordCount = 0;
    uint32_t profileRecordSize = 0;
    uint32_t profileEventCount = 0;
    QByteArray profileRecords;

private:
    QByteArray read(uint8_t opcode, uint32_t length);
    void write(uint8_t opcode, const QByteArray &payload);

    QByteArray m_in;
    QByteArray m_readReply;              // ATTR_READ_2's answer, once its payload has arrived
    uint8_t m_pendingWrite = 0;          // a write whose payload hasn't all arrived
    uint32_t m_pendingLength = 0;
    bool m_hasPending = false;

    uint32_t m_frameW = 0, m_frameH = 0, m_frameBpp = 0;
    QByteArray m_frame;
    qsizetype m_frameOffset = 0;
    qsizetype m_textOffset = 0;
};
