/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2025-2026 OpenMV, LLC.
 *
 * A simulated OpenMV Cam: the device side of the OpenMV protocol, as the firmware implements it
 * (protocol/omv_protocol.c in the openmv repository), driven entirely in memory. Feed it the bytes
 * the host sends and it returns the bytes the camera would send back. Faults -- lost, corrupted,
 * stale and duplicated responses -- can be injected to exercise the host's recovery paths.
 */

#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QByteArrayView>
#include <QtCore/QList>
#include <QtCore/QMap>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QVector>

#include <cstdint>

class FakeDevice
{
public:
    struct Channel
    {
        uint8_t id = 0;
        uint8_t flags = 0;
        QByteArray name;
        QByteArray data;            // what READ returns (and SIZE reports)
        QVector<uint32_t> shape;    // what SHAPE returns (empty: no shape)
        bool consumeOnRead = false; // stdout-style: a read drains the data
        bool ready = false;         // the channel's POLL bit
        bool lockable = false;
        bool locked = false;
    };

    struct Ioctl
    {
        uint8_t channel;
        uint32_t cmd;
        QList<uint32_t> args;
    };

    // Channel flags, as the firmware reports them.
    enum : uint8_t {
        READ = 1 << 0, WRITE = 1 << 1, EXEC = 1 << 2, LOCK = 1 << 3,
        STREAM = 1 << 4, DYNAMIC = 1 << 5, PHYSICAL = 1 << 6,
    };

    FakeDevice();

    // Host bytes in, device bytes out.
    QByteArray feed(QByteArrayView in);

    // Queue an event to go out ahead of the next response (or now, from emitEvent()).
    void queueEvent(uint8_t channel, uint16_t event);
    QByteArray emitEvent(uint8_t channel, uint16_t event);

    // Channels: the defaults are transport (0), stdin (1), stdout (2) and stream (3).
    Channel &channel(uint8_t id) { return channels[id]; }
    Channel &addChannel(uint8_t id, const QByteArray &name, uint8_t flags);

    // Build a stream-channel frame: the firmware's header plus pixel data.
    static QByteArray frame(uint32_t width, uint32_t height, uint32_t pixformat,
                            const QByteArray &pixels, bool withFps = true, float fps = 30.0f);
    void setFrame(const QByteArray &frame);

    // What the device reports.
    uint8_t protocolVersion[3] = {1, 0, 2};
    uint8_t bootloaderVersion[3] = {1, 0, 4};
    uint8_t firmwareVersion[3] = {6, 0, 0};
    // Bits 0-7: GPU..PMU, 8-15: PMU event counters (1), 16: WiFi, 19: Ethernet, 20: USB HS.
    uint32_t hwCaps = 0x001901FFu;
    uint32_t streamBufferKb = 600;

    // The device's protocol configuration (the firmware's USB defaults).
    bool crc = true;
    bool seq = true;
    bool ack = true;
    bool events = true;
    uint16_t maxPayload = 4082;
    // The payload the device starts with (and returns to on a sync or soft reboot): 4082 for a
    // 4 KB protocol buffer, 8178 on boards with 8 KB, such as the OpenMV N6.
    uint16_t defaultMaxPayload = 4082;

    // A soft reboot as the firmware does it when a script it didn't start through the protocol
    // ends (main.py, say): the protocol restarts with its defaults and sequence 0, and the host
    // isn't told.
    void softReboot();

    // State the host drives.
    QMap<uint8_t, Channel> channels;
    QByteArray script;
    QStringList executed;
    bool running = false;
    bool streaming = false;
    int stops = 0;
    bool resetRequested = false;
    bool bootRequested = false;
    QList<Ioctl> ioctls;
    int received = 0;     // commands processed
    QList<uint8_t> opcodes;

    // Faults: each counts down per response (events are never affected).
    int dropResponses = 0;     // the response is lost on the wire
    int corruptResponses = 0;  // a payload byte flips (the host sees a CRC error)
    int corruptHeaders = 0;    // a header byte flips
    int staleResponses = 0;    // an extra, unrelated response goes out first
    int duplicateResponses = 0; // the response is sent twice
    int nakNext = 0;           // answer the next command with a NAK carrying nakStatus
    uint8_t dropOpcode = 0xFF; // lose every response to this opcode...
    int dropOpcodeCount = 0;   // ...this many times
    uint16_t nakStatus = 0x01;
    bool lockBusy = false;     // LOCK answers BUSY
    bool silent = false;       // the device has gone away
    int shortReads = 0;        // a READ returns one byte less than asked for
    uint8_t silenceOn = 0xFF;  // the device goes away on receiving this opcode
    // Answer the next command with this opcode with this payload instead (empty: a bare reply).
    QMap<uint8_t, QByteArray> replyWith;

    static constexpr uint8_t STDIN = 1;
    static constexpr uint8_t STDOUT = 2;
    static constexpr uint8_t STREAM_CH = 3;

private:
    void process(uint8_t channel, uint8_t opcode, const QByteArray &payload);
    void send(uint8_t opcode, uint8_t channel, const QByteArray &payload, uint8_t flags = 0);
    void sendStatus(uint8_t opcode, uint8_t channel, uint16_t status);
    QByteArray packet(uint8_t seq, uint8_t channel, uint8_t flags, uint8_t opcode,
                      const QByteArray &payload) const;

    QByteArray m_in;
    QByteArray m_out;
    QList<QPair<uint8_t, uint16_t>> m_queuedEvents;
    uint8_t m_sequence = 0;
};
