/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2025-2026 OpenMV, LLC.
 */

#include "fakedevice.h"

#include "omv_crc.h"

#include <QtCore/QDataStream>
#include <QtCore/QIODevice>

#include <cstring>
#include <utility>

namespace {

enum : uint8_t {
    F_ACK = 1 << 0, F_NAK = 1 << 1, F_RTX = 1 << 2, F_ACK_REQ = 1 << 3,
    F_FRAGMENT = 1 << 4, F_EVENT = 1 << 5,
};

enum : uint8_t {
    PROTO_SYNC = 0x00, PROTO_GET_CAPS = 0x01, PROTO_SET_CAPS = 0x02, PROTO_STATS = 0x03,
    PROTO_VERSION = 0x04, SYS_RESET = 0x10, SYS_BOOT = 0x11, SYS_INFO = 0x12, SYS_EVENT = 0x13,
    SYS_MEMORY = 0x14, CHANNEL_LIST = 0x20, CHANNEL_POLL = 0x21, CHANNEL_LOCK = 0x22,
    CHANNEL_UNLOCK = 0x23, CHANNEL_SHAPE = 0x24, CHANNEL_SIZE = 0x25, CHANNEL_READ = 0x26,
    CHANNEL_WRITE = 0x27, CHANNEL_IOCTL = 0x28, CHANNEL_EVENT = 0x29,
};

enum : uint16_t {
    S_SUCCESS = 0x00, S_FAILED = 0x01, S_INVALID = 0x02, S_BUSY = 0x04, S_CHECKSUM = 0x05,
    S_SEQUENCE = 0x06, S_OVERFLOW = 0x07,
};

constexpr int HEADER_SIZE = 10;
constexpr uint16_t MIN_PAYLOAD = 52;

uint16_t le16(const char *p)
{
    return uint16_t(uint8_t(p[0]) | (uint8_t(p[1]) << 8));
}

uint32_t le32(const char *p)
{
    return uint32_t(uint8_t(p[0])) | (uint32_t(uint8_t(p[1])) << 8)
         | (uint32_t(uint8_t(p[2])) << 16) | (uint32_t(uint8_t(p[3])) << 24);
}

void put16(QByteArray &b, uint16_t v)
{
    b.append(char(v & 0xFF));
    b.append(char(v >> 8));
}

void put32(QByteArray &b, uint32_t v)
{
    for (int i = 0; i < 4; ++i) {
        b.append(char((v >> (8 * i)) & 0xFF));
    }
}

} // namespace

FakeDevice::FakeDevice()
{
    addChannel(0, "transport", PHYSICAL);
    addChannel(STDIN, "stdin", WRITE | EXEC);
    Channel &out = addChannel(STDOUT, "stdout", READ);
    out.consumeOnRead = true;
    Channel &stream = addChannel(STREAM_CH, "stream", READ | LOCK | STREAM);
    stream.lockable = true;
}

FakeDevice::Channel &FakeDevice::addChannel(uint8_t id, const QByteArray &name, uint8_t flags)
{
    Channel c;
    c.id = id;
    c.name = name;
    c.flags = flags;
    c.lockable = flags & LOCK;
    channels[id] = c;
    return channels[id];
}

QByteArray FakeDevice::frame(uint32_t width, uint32_t height, uint32_t pixformat,
                             const QByteArray &pixels, bool withFps, float fps)
{
    QByteArray f;
    put32(f, width);
    put32(f, height);
    put32(f, pixformat);
    put32(f, uint32_t(pixels.size()));
    put32(f, withFps ? 24 : 20);
    if (withFps) {
        uint32_t bits;
        std::memcpy(&bits, &fps, 4);
        put32(f, bits);
    }
    f.append(pixels);
    return f;
}

void FakeDevice::setFrame(const QByteArray &f)
{
    Channel &s = channels[STREAM_CH];
    s.data = f;
    s.ready = !f.isEmpty();
}

void FakeDevice::queueEvent(uint8_t channel, uint16_t event)
{
    m_queuedEvents.append(qMakePair(channel, event));
}

QByteArray FakeDevice::emitEvent(uint8_t channel, uint16_t event)
{
    m_out.clear();
    if (events) {
        QByteArray p;
        put16(p, event);
        send(channel ? CHANNEL_EVENT : SYS_EVENT, channel, p, F_EVENT);
    }
    return std::exchange(m_out, QByteArray());
}

QByteArray FakeDevice::packet(uint8_t seq_, uint8_t channel, uint8_t flags, uint8_t opcode,
                              const QByteArray &payload) const
{
    QByteArray p;
    put16(p, 0xD5AA);
    p.append(char(seq_));
    p.append(char(channel));
    p.append(char(flags));
    p.append(char(opcode));
    put16(p, uint16_t(payload.size()));
    put16(p, crc ? omv::crc16(QByteArrayView(p.constData(), 8)) : 0);
    if (!payload.isEmpty()) {
        p.append(payload);
        put32(p, crc ? omv::crc32(payload) : 0);
    }
    return p;
}

void FakeDevice::send(uint8_t opcode, uint8_t channel, const QByteArray &payload, uint8_t flags)
{
    const bool event = flags & F_EVENT;
    if (ack && !event) {
        flags |= F_ACK_REQ; // the host ACKs it; this device does not wait for the ACK
    }

    // Large payloads go out as fragments, each but the last flagged FRAGMENT.
    qsizetype offset = 0;
    do {
        const qsizetype len = qMin<qsizetype>(payload.size() - offset, maxPayload);
        const bool last = (offset + len) >= payload.size();
        const uint8_t f = uint8_t(flags | (last ? 0 : F_FRAGMENT));
        QByteArray p = packet(m_sequence, channel, f, opcode, payload.mid(offset, len));

        if (!event && corruptHeaders > 0) {
            --corruptHeaders;
            p[2] = char(p[2] ^ 0x5A); // breaks the header CRC
        } else if (!event && corruptResponses > 0 && p.size() > HEADER_SIZE) {
            --corruptResponses;
            p[HEADER_SIZE] = char(p[HEADER_SIZE] ^ 0xFF); // breaks the payload CRC
        }

        if (!event && dropResponses > 0) {
            --dropResponses; // lost on the wire -- the device still counted it
        } else if (!event && opcode == dropOpcode && dropOpcodeCount > 0) {
            if (last) {
                --dropOpcodeCount;
            }
        } else {
            m_out.append(p);
            if (!event && duplicateResponses > 0) {
                --duplicateResponses;
                m_out.append(p);
            }
        }

        if (!event) {
            ++m_sequence;
        }
        offset += len;
    } while (offset < payload.size());
}

void FakeDevice::softReboot()
{
    crc = seq = ack = events = true;
    maxPayload = defaultMaxPayload;
    m_sequence = 0;
    running = false;
}

void FakeDevice::sendStatus(uint8_t opcode, uint8_t channel, uint16_t status)
{
    if (status == S_SUCCESS) {
        send(opcode, channel, QByteArray(), F_ACK);
    } else {
        QByteArray p;
        put16(p, status);
        send(opcode, channel, p, F_NAK);
    }
}

QByteArray FakeDevice::feed(QByteArrayView in)
{
    m_out.clear();
    if (silent) {
        return QByteArray();
    }
    m_in.append(in.data(), in.size());

    for (;;) {
        // Hunt for the sync word.
        const int sync = m_in.indexOf(QByteArray("\xAA\xD5", 2));
        if (sync < 0) {
            m_in = m_in.right(1);
            break;
        }
        m_in.remove(0, sync);
        if (m_in.size() < HEADER_SIZE) {
            break;
        }

        const char *h = m_in.constData();
        const uint8_t pseq = uint8_t(h[2]);
        const uint8_t channel = uint8_t(h[3]);
        const uint8_t flags = uint8_t(h[4]);
        const uint8_t opcode = uint8_t(h[5]);
        const uint16_t length = le16(h + 6);

        if (crc && le16(h + 8) != omv::crc16(QByteArrayView(h, 8))) {
            m_in.remove(0, 1); // not a packet: keep hunting
            continue;
        }
        if (length > maxPayload) {
            sendStatus(opcode, channel, S_OVERFLOW);
            m_in.remove(0, 1);
            continue;
        }
        const bool seqOk = !seq || pseq == m_sequence || (flags & (F_ACK | F_NAK))
                        || opcode == SYS_EVENT || opcode == CHANNEL_EVENT || opcode == PROTO_SYNC;
        if (!seqOk) {
            sendStatus(opcode, channel, S_SEQUENCE);
            m_in.remove(0, 1);
            continue;
        }

        const int total = HEADER_SIZE + length + (length ? 4 : 0);
        if (m_in.size() < total) {
            break; // wait for the rest
        }
        const QByteArray payload = m_in.mid(HEADER_SIZE, length);
        const bool payloadOk = !length || !crc
                            || le32(m_in.constData() + HEADER_SIZE + length) == omv::crc32(payload);
        m_in.remove(0, total);

        if (!payloadOk) {
            sendStatus(opcode, channel, S_CHECKSUM);
        } else if (channel != 0 && opcode < CHANNEL_LIST) {
            sendStatus(opcode, channel, S_INVALID); // system commands belong on channel 0
        } else if (flags & (F_ACK | F_NAK)) {
            // The host acknowledging one of ours: nothing to do.
        } else {
            for (const auto &e : std::as_const(m_queuedEvents)) {
                QByteArray p;
                put16(p, e.second);
                if (events) {
                    send(e.first ? CHANNEL_EVENT : SYS_EVENT, e.first, p, F_EVENT);
                }
            }
            m_queuedEvents.clear();
            if (staleResponses > 0) {
                --staleResponses;
                QByteArray p;
                put32(p, 0xDEADBEEF);
                send(CHANNEL_SIZE, STDOUT, p); // a late answer to some earlier command
            }
            process(channel, opcode, payload);
        }
    }

    return std::exchange(m_out, QByteArray());
}

void FakeDevice::process(uint8_t channel, uint8_t opcode, const QByteArray &payload)
{
    ++received;
    opcodes.append(opcode);

    if (nakNext > 0 && opcode != PROTO_SYNC) {
        --nakNext;
        sendStatus(opcode, channel, nakStatus);
        return;
    }
    if (opcode == silenceOn) {
        silent = true;
        return;
    }
    if (replyWith.contains(opcode)) {
        send(opcode, channel, replyWith.take(opcode));
        return;
    }

    switch (opcode) {
    case PROTO_SYNC:
        // Back to the defaults, as on a fresh connection.
        crc = seq = ack = events = true;
        maxPayload = defaultMaxPayload;
        m_sequence = 0;
        sendStatus(opcode, channel, S_SUCCESS);
        m_sequence = 0;
        break;

    case PROTO_GET_CAPS: {
        QByteArray p;
        put32(p, (crc ? 1u : 0u) | (seq ? 2u : 0u) | (ack ? 4u : 0u) | (events ? 8u : 0u));
        put16(p, maxPayload);
        p.append(QByteArray(10, '\0'));
        send(opcode, channel, p);
        break;
    }

    case PROTO_SET_CAPS: {
        const uint16_t mp = payload.size() >= 6 ? le16(payload.constData() + 4) : 0;
        if (payload.size() != 16 || mp < MIN_PAYLOAD || mp > defaultMaxPayload) {
            sendStatus(opcode, channel, S_INVALID);
            break;
        }
        sendStatus(opcode, channel, S_SUCCESS); // ACK before the new caps apply
        const uint32_t f = le32(payload.constData());
        crc = f & 1;
        seq = f & 2;
        ack = f & 4;
        events = f & 8;
        maxPayload = mp;
        break;
    }

    case PROTO_STATS: {
        QByteArray p;
        for (uint32_t i = 0; i < 8; ++i) {
            put32(p, (i + 1) * 10);
        }
        send(opcode, channel, p);
        break;
    }

    case PROTO_VERSION: {
        QByteArray p;
        p.append(reinterpret_cast<const char *>(protocolVersion), 3);
        p.append(reinterpret_cast<const char *>(bootloaderVersion), 3);
        p.append(reinterpret_cast<const char *>(firmwareVersion), 3);
        p.append(QByteArray(7, '\0'));
        send(opcode, channel, p);
        break;
    }

    case SYS_RESET:
        resetRequested = true; // the camera resets; nothing comes back
        break;

    case SYS_BOOT:
        bootRequested = true;
        break;

    case SYS_INFO: {
        QByteArray p;
        put32(p, 0x411FD220);                                    // cpu_id
        put32(p, 0x11111111); put32(p, 0x22222222); put32(p, 0x33333333); // device_id
        put32(p, (0x37C5u << 16) | 0x1206u);                     // usb_id
        put32(p, 0x7936); put32(p, 0); put32(p, 0x5343);        // sensor chip ids
        put32(p, 0); put32(p, 0);                                // id reserved
        put32(p, hwCaps); put32(p, 0);                           // hw caps
        put32(p, 32768); put32(p, 4096); put32(p, 2048); put32(p, streamBufferKb); // memory
        put32(p, 0); put32(p, 0); put32(p, 0);                   // memory reserved
        send(opcode, channel, p);
        break;
    }

    case SYS_MEMORY: {
        QByteArray p;
        p.append(char(2));
        p.append(QByteArray(3, '\0'));
        for (uint8_t type = 0; type < 2; ++type) {
            p.append(char(type));
            p.append(char(0));
            put16(p, type ? 0x0003 : 0);
            put32(p, 1000u * (type + 1)); // total
            put32(p, 400);                // used
            put32(p, 600);                // free
            put32(p, type ? 50 : 0);      // persist
            put32(p, type ? 700 : 0);     // peak
        }
        send(opcode, channel, p);
        break;
    }

    case CHANNEL_LIST: {
        QByteArray p;
        for (const Channel &c : std::as_const(channels)) {
            p.append(char(c.id));
            p.append(char(c.flags));
            QByteArray name = c.name.left(13);
            name.append(QByteArray(14 - name.size(), '\0'));
            p.append(name);
        }
        send(opcode, channel, p);
        break;
    }

    case CHANNEL_POLL: {
        uint32_t bits = 0;
        for (const Channel &c : std::as_const(channels)) {
            const bool ready = (c.id == STDIN) ? running
                             : (c.id == STDOUT) ? !c.data.isEmpty()
                             : c.ready;
            if (ready) {
                bits |= 1u << c.id;
            }
        }
        QByteArray p;
        put32(p, bits);
        send(opcode, channel, p);
        break;
    }

    case CHANNEL_LOCK:
    case CHANNEL_UNLOCK: {
        auto it = channels.find(channel);
        if (it == channels.end() || !it->lockable || (opcode == CHANNEL_LOCK && lockBusy)) {
            sendStatus(opcode, channel, S_BUSY);
            break;
        }
        it->locked = (opcode == CHANNEL_LOCK);
        sendStatus(opcode, channel, S_SUCCESS);
        break;
    }

    case CHANNEL_SIZE: {
        auto it = channels.find(channel);
        if (it == channels.end() || !(it->flags & READ)) {
            sendStatus(opcode, channel, S_INVALID);
            break;
        }
        QByteArray p;
        put32(p, uint32_t(it->data.size()));
        send(opcode, channel, p);
        break;
    }

    case CHANNEL_SHAPE: {
        auto it = channels.find(channel);
        if (it == channels.end() || it->shape.isEmpty()) {
            sendStatus(opcode, channel, S_INVALID);
            break;
        }
        QByteArray p;
        for (uint32_t v : std::as_const(it->shape)) {
            put32(p, v);
        }
        send(opcode, channel, p);
        break;
    }

    case CHANNEL_READ: {
        auto it = channels.find(channel);
        if (it == channels.end() || payload.size() < 8 || !(it->flags & READ)) {
            sendStatus(opcode, channel, S_INVALID);
            break;
        }
        const uint32_t offset = le32(payload.constData());
        const uint32_t length = le32(payload.constData() + 4);
        if (!length) {
            sendStatus(opcode, channel, S_INVALID);
            break;
        }
        QByteArray data = it->data.mid(offset, length);
        if (shortReads > 0 && data.size() > 1) {
            --shortReads;
            data.chop(1);
        }
        if (data.isEmpty()) {
            sendStatus(opcode, channel, S_FAILED);
            break;
        }
        if (it->consumeOnRead) {
            it->data.remove(0, data.size());
        }
        send(opcode, channel, data);
        break;
    }

    case CHANNEL_WRITE: {
        auto it = channels.find(channel);
        if (it == channels.end() || payload.size() < 8 || !(it->flags & WRITE)) {
            sendStatus(opcode, channel, S_FAILED);
            break;
        }
        const uint32_t offset = le32(payload.constData());
        const QByteArray data = payload.mid(8);
        if (channel == STDIN || it->name == "stdin") {
            script.resize(qMax<qsizetype>(script.size(), offset));
            script.replace(offset, data.size(), data);
        } else {
            it->data = data;
        }
        sendStatus(opcode, channel, S_SUCCESS);
        break;
    }

    case CHANNEL_IOCTL: {
        if (payload.size() < 4) {
            sendStatus(opcode, channel, S_INVALID);
            break;
        }
        Ioctl io;
        io.channel = channel;
        io.cmd = le32(payload.constData());
        for (int i = 4; i + 4 <= payload.size(); i += 4) {
            io.args.append(le32(payload.constData() + i));
        }
        ioctls.append(io);

        const bool isStdin = channels.value(channel).name == "stdin";
        if (isStdin && io.cmd == 0x03) {            // STDIN_RESET
            script.clear();
        } else if (isStdin && io.cmd == 0x02) {     // STDIN_EXEC
            executed.append(QString::fromUtf8(script));
            running = true;
            sendStatus(opcode, channel, S_SUCCESS);
            if (events) {
                QByteArray p;
                put16(p, 1);
                send(CHANNEL_EVENT, channel, p, F_EVENT);
            }
            break;
        } else if (isStdin && io.cmd == 0x01) {     // STDIN_STOP
            ++stops;
            running = false;
            sendStatus(opcode, channel, S_SUCCESS);
            if (events) {
                QByteArray p;
                put16(p, 0);
                send(CHANNEL_EVENT, channel, p, F_EVENT);
            }
            break;
        } else if (channel == STREAM_CH && io.cmd == 0x00 && !io.args.isEmpty()) {
            streaming = io.args.first();            // STREAM_CTRL
        }
        sendStatus(opcode, channel, S_SUCCESS);
        break;
    }

    default:
        sendStatus(opcode, channel, S_INVALID);
        break;
    }
}
