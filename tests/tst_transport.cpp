/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2025-2026 OpenMV, LLC.
 */

#include "fakeport.h"
#include "testlog.h"
#include "omv_constants.h"
#include "omv_crc.h"
#include "omv_debug.h"
#include "omv_exceptions.h"
#include "omv_transport.h"

#include <QtTest/QtTest>

using namespace omv;

namespace {

// A packet exactly as the camera puts it on the wire.
QByteArray pkt(uint8_t seq, uint8_t ch, uint8_t flags, uint8_t op,
               const QByteArray &payload = QByteArray(), bool crc = true)
{
    QByteArray p;
    p.append(char(0xAA)).append(char(0xD5));
    p.append(char(seq)).append(char(ch)).append(char(flags)).append(char(op));
    p.append(char(payload.size() & 0xFF)).append(char(payload.size() >> 8));
    const uint16_t h = crc ? crc16(QByteArrayView(p.constData(), 8)) : 0;
    p.append(char(h & 0xFF)).append(char(h >> 8));
    if (!payload.isEmpty()) {
        p.append(payload);
        const uint32_t c = crc ? crc32(payload) : 0;
        for (int i = 0; i < 4; ++i) {
            p.append(char((c >> (8 * i)) & 0xFF));
        }
    }
    return p;
}

QByteArray status(uint16_t s)
{
    return QByteArray(1, char(s & 0xFF)) + QByteArray(1, char(s >> 8));
}

} // namespace

class TestTransport : public QObject
{
    Q_OBJECT

    struct Rig
    {
        FakePort port;
        QList<QPair<uint8_t, uint16_t>> events;
        OMVTransport transport;

        explicit Rig(double timeout = 0.2, double dropRate = 0.0)
            : transport(&port, true, true, 4082, timeout,
                        [this](uint8_t ch, uint16_t ev) { events.append(qMakePair(ch, ev)); },
                        dropRate) {}
    };

private slots:
    void init()
    {
        // Exercise the logging paths too; the lines go nowhere.
        enableTestLogging();
    }

    void cleanup()
    {
        OMVTransport::setLoggingEnabled(false);
        OMVTransport::setFragmentLoggingEnabled(false);
        OMVDebug::setEnabled(false);
        OMVDebug::setSink(nullptr);
    }

    void loggingFlags()
    {
        enableTestLogging(true);
        QVERIFY(OMVTransport::isLoggingEnabled());
        QVERIFY(OMVTransport::isFragmentLoggingEnabled());
        OMVTransport::setLoggingEnabled(false);
        QVERIFY(!OMVTransport::isLoggingEnabled());
    }

    void encodesPackets()
    {
        Rig r;
        r.transport.send_packet(OMVPOpcode::CHANNEL_READ, 3, 0, QByteArray("\x01\x02", 2));
        QCOMPARE(r.port.sent(), pkt(0, 3, 0, OMVPOpcode::CHANNEL_READ, QByteArray("\x01\x02", 2)));

        r.port.clearSent();
        r.transport.send_packet(OMVPOpcode::PROTO_SYNC, 0, 0, QByteArrayView(), 7);
        QCOMPARE(r.port.sent(), pkt(7, 0, 0, OMVPOpcode::PROTO_SYNC)); // explicit sequence
        QCOMPARE(r.transport.stats.sent, 2u);
    }

    void encodesWithoutCrc()
    {
        Rig r;
        r.transport.update_caps(false, false, false, 1000);
        r.transport.send_packet(OMVPOpcode::CHANNEL_SIZE, 2, 0, QByteArray("x"));
        QCOMPARE(r.port.sent(), pkt(0, 2, 0, OMVPOpcode::CHANNEL_SIZE, QByteArray("x"), false));
    }

    void sendErrors()
    {
        Rig r;
        QVERIFY_THROWS_EXCEPTION(OMVPException,
            r.transport.send_packet(0x26, 3, 0, QByteArray(5000, 'x'))); // over max_payload

        r.port.failWrites(true);
        QVERIFY_THROWS_EXCEPTION(OMVPTimeoutException, r.transport.send_packet(0x00, 0, 0));
        r.port.failWrites(false);

        r.port.close();
        QVERIFY_THROWS_EXCEPTION(OMVPTimeoutException, r.transport.send_packet(0x00, 0, 0));
        QVERIFY_THROWS_EXCEPTION(OMVPException, r.transport.recv_packet());
    }

    void shortWritesComplete()
    {
        Rig r;
        r.port.shortWrites(2); // the first two writes take only 3 bytes each
        r.transport.send_packet(OMVPOpcode::PROTO_SYNC, 0, 0);
        QCOMPARE(r.port.sent(), pkt(0, 0, 0, OMVPOpcode::PROTO_SYNC));
    }

    void receivesAckAndPayload()
    {
        Rig r;
        r.port.inject(pkt(0, 0, OMVPFlags::ACK, OMVPOpcode::PROTO_SYNC));
        QCOMPARE(r.transport.recv_packet(), QVariant(true));

        r.port.inject(pkt(1, 2, 0, OMVPOpcode::CHANNEL_SIZE, QByteArray("abcd")));
        QCOMPARE(r.transport.recv_packet().toByteArray(), QByteArray("abcd"));
        QCOMPARE(r.transport.stats.received, 2u);
    }

    void reassemblesFragments()
    {
        Rig r;
        r.port.inject(pkt(0, 3, OMVPFlags::FRAGMENT, 0x26, QByteArray("hello ")));
        r.port.inject(pkt(1, 3, OMVPFlags::FRAGMENT, 0x26, QByteArray("big ")));
        r.port.inject(pkt(2, 3, 0, 0x26, QByteArray("world")));
        QCOMPARE(r.transport.recv_packet().toByteArray(), QByteArray("hello big world"));
    }

    void nakStatuses()
    {
        Rig r;
        r.port.inject(pkt(0, 0, OMVPFlags::NAK, 0x26, status(OMVPStatus::CHECKSUM)));
        QVERIFY_THROWS_EXCEPTION(OMVPChecksumException, r.transport.recv_packet());
        r.port.inject(pkt(1, 0, OMVPFlags::NAK, 0x26, status(OMVPStatus::SEQUENCE)));
        QVERIFY_THROWS_EXCEPTION(OMVPSequenceException, r.transport.recv_packet());
        r.port.inject(pkt(2, 0, OMVPFlags::NAK, 0x26, status(OMVPStatus::TIMEOUT)));
        QVERIFY_THROWS_EXCEPTION(OMVPTimeoutException, r.transport.recv_packet());
        r.port.inject(pkt(3, 0, OMVPFlags::NAK, 0x26, status(OMVPStatus::INVALID)));
        QVERIFY_THROWS_EXCEPTION(OMVPException, r.transport.recv_packet());

        // FAILED returns the payload (a short read); BUSY is false.
        r.port.inject(pkt(4, 0, OMVPFlags::NAK, 0x26, status(OMVPStatus::FAILED)));
        QCOMPARE(r.transport.recv_packet().toByteArray(), status(OMVPStatus::FAILED));
        r.port.inject(pkt(5, 0, OMVPFlags::NAK, 0x22, status(OMVPStatus::BUSY)));
        QCOMPARE(r.transport.recv_packet(), QVariant(false));
    }

    void deliversEvents()
    {
        Rig r;
        r.port.inject(pkt(0, 3, OMVPFlags::EVENT, OMVPOpcode::CHANNEL_EVENT, status(0xFFFF)));
        r.port.inject(pkt(0, 0, OMVPFlags::EVENT, OMVPOpcode::SYS_EVENT)); // no payload: 0xFFFF
        r.port.inject(pkt(0, 0, OMVPFlags::ACK, OMVPOpcode::PROTO_SYNC));
        QCOMPARE(r.transport.recv_packet(), QVariant(true));
        QCOMPARE(r.events.size(), 2);
        QCOMPARE(r.events.at(0), qMakePair(uint8_t(3), uint16_t(0xFFFF)));
        QCOMPARE(r.events.at(1).second, uint16_t(0xFFFF));
    }

    void pollingForEvents()
    {
        Rig r;
        QVERIFY(!r.transport.recv_packet(true).isValid()); // nothing pending: None
        r.port.inject(pkt(0, 1, OMVPFlags::EVENT, OMVPOpcode::CHANNEL_EVENT, status(1)));
        QVERIFY(!r.transport.recv_packet(true).isValid());
        QCOMPARE(r.events.size(), 1);
    }

    void rejectsCorruptHeaders()
    {
        Rig r;
        QByteArray bad = pkt(0, 2, 0, 0x25, QByteArray("abcd"));
        bad[3] = char(9); // the header CRC no longer matches
        r.port.inject(bad);
        r.port.inject(pkt(1, 2, 0, 0x25, QByteArray("good")));
        QCOMPARE(r.transport.recv_packet().toByteArray(), QByteArray("good"));
        QVERIFY(r.transport.stats.checksum >= 1);
    }

    void rejectsCorruptPayloads()
    {
        Rig r;
        QByteArray bad = pkt(0, 2, 0, 0x25, QByteArray("abcd"));
        bad[10] = 'X';
        r.port.inject(bad);
        r.port.inject(pkt(1, 2, 0, 0x25, QByteArray("good")));
        QCOMPARE(r.transport.recv_packet().toByteArray(), QByteArray("good"));
        QCOMPARE(r.transport.stats.checksum, 1u);
    }

    void rejectsOversizedPackets()
    {
        Rig r;
        r.transport.update_caps(true, true, false, 64);
        r.port.inject(pkt(0, 2, 0, 0x25, QByteArray(100, 'x')));
        r.port.inject(pkt(1, 2, 0, 0x25, QByteArray("ok")));
        QCOMPARE(r.transport.recv_packet().toByteArray(), QByteArray("ok"));
    }

    // A late answer to an earlier command is not the answer to this one.
    void skipsStaleResponses()
    {
        Rig r;
        r.port.inject(pkt(0, 2, 0, OMVPOpcode::CHANNEL_SIZE, QByteArray("old!")));
        r.port.inject(pkt(1, 0, 0, OMVPOpcode::CHANNEL_POLL, QByteArray("new!")));
        QCOMPARE(r.transport.recv_packet(false, false, -1, OMVPOpcode::CHANNEL_POLL, 0).toByteArray(),
                 QByteArray("new!"));
    }

    // A packet lost on the wire shows up as a sequence gap; the next packet is still taken.
    void acceptsSequenceGaps()
    {
        Rig r;
        r.port.inject(pkt(5, 2, 0, 0x25, QByteArray("late")));
        QCOMPARE(r.transport.recv_packet().toByteArray(), QByteArray("late"));
        QCOMPARE(r.transport.stats.sequence, 1u);
    }

    void ignoresRetransmissionsAndAcksRequests()
    {
        Rig r;
        r.port.inject(pkt(9, 2, OMVPFlags::RTX | OMVPFlags::ACK_REQ, 0x25, QByteArray("dupe")));
        r.port.inject(pkt(0, 2, OMVPFlags::ACK_REQ, 0x25, QByteArray("real")));
        QCOMPARE(r.transport.recv_packet().toByteArray(), QByteArray("real"));
        // Both packets that asked for an ACK got one.
        QCOMPARE(r.port.sent().count(QByteArray("\xAA\xD5", 2)), 2);
    }

    void timesOut()
    {
        Rig r(0.05);
        QVERIFY_THROWS_EXCEPTION(OMVPTimeoutException, r.transport.recv_packet());
        // The short timeout is the port's stall timeout.
        QVERIFY_THROWS_EXCEPTION(OMVPTimeoutException, r.transport.recv_packet(false, true));
        QVERIFY_THROWS_EXCEPTION(OMVPTimeoutException, r.transport.recv_packet(false, false, 20));
    }

    // On Windows a serial read can stall until something is written, so an unreliable (serial)
    // port gets a keep-alive byte while the host waits. A reliable (TCP) one never does.
    void keepAlivesOnlyOnUnreliablePorts()
    {
        Rig serialLike(0.05);
        serialLike.port.setReliable(false);
        QVERIFY_THROWS_EXCEPTION(OMVPTimeoutException, serialLike.transport.recv_packet());
#ifdef Q_OS_WIN
        QVERIFY(serialLike.port.sent().contains('\0'));
        serialLike.port.failWrites(true);
        QVERIFY_THROWS_EXCEPTION(OMVPTimeoutException, serialLike.transport.recv_packet());
#endif

        Rig tcp(0.05);
        QVERIFY_THROWS_EXCEPTION(OMVPTimeoutException, tcp.transport.recv_packet());
        QVERIFY(tcp.port.sent().isEmpty());
    }

    void simulatedDropsLoseEverything()
    {
        Rig r(0.05, 1.0);
        r.port.inject(pkt(0, 2, OMVPFlags::ACK_REQ, 0x25, QByteArray("gone")));
        QVERIFY_THROWS_EXCEPTION(OMVPTimeoutException, r.transport.recv_packet());
        QCOMPARE(r.port.sent().size(), 0); // its ACK was "dropped" too
    }

    void resetSequence()
    {
        Rig r;
        r.port.inject(pkt(0, 2, 0, 0x25, QByteArray("a")));
        r.transport.recv_packet();
        r.transport.reset_sequence();
        r.port.clearSent();
        r.transport.send_packet(OMVPOpcode::PROTO_SYNC, 0, 0);
        QCOMPARE(uint8_t(r.port.sent().at(2)), uint8_t(0));
    }

    // A response reassembled from fragments to exactly 64 KB (a raw 256x256 grayscale frame, say)
    // is its payload, not a bare ACK: its size doesn't fit -- and used to wrap in -- the 16-bit
    // length field.
    void reassembles64KB()
    {
        Rig r;
        const QByteArray data(65536, 'f');
        uint8_t seq = 0;
        for (qsizetype off = 0; off < data.size(); off += 4082, ++seq) {
            const QByteArray part = data.mid(off, 4082);
            const bool last = (off + part.size()) >= data.size();
            r.port.inject(pkt(seq, 3, last ? 0 : OMVPFlags::FRAGMENT, 0x26, part));
        }
        const QVariant resp = r.transport.recv_packet();
        QCOMPARE(resp.typeId(), int(QMetaType::QByteArray));
        QCOMPARE(resp.toByteArray().size(), 65536);
    }

    // An ACK carries the sequence of the packet it acknowledges -- which, after a gap, isn't the
    // one the host expected. The camera only accepts an ACK whose sequence matches.
    void acksCarryThePacketsSequence()
    {
        Rig r;
        r.port.inject(pkt(7, 2, OMVPFlags::ACK_REQ, 0x25, QByteArray("gap")));
        QCOMPARE(r.transport.recv_packet().toByteArray(), QByteArray("gap"));
        QCOMPARE(r.port.sent(), pkt(7, 2, OMVPFlags::ACK, 0x25));
    }

    // A message that grows past the limit (its last fragment lost, or a desync) is dropped, and
    // the next response still gets through.
    void dropsRunawayMessages()
    {
        Rig r;
        r.transport.set_max_message_size(100);
        r.port.inject(pkt(0, 3, OMVPFlags::FRAGMENT, 0x26, QByteArray(60, 'a')));
        r.port.inject(pkt(1, 3, OMVPFlags::FRAGMENT, 0x26, QByteArray(60, 'b')));
        r.port.inject(pkt(2, 3, 0, 0x26, QByteArray("ok")));
        QCOMPARE(r.transport.recv_packet().toByteArray(), QByteArray("ok"));
        QCOMPARE(r.transport.stats.checksum, 1u);
    }

    // A partly written packet whose rest never drains times out.
    void stuckWritesTimeOut()
    {
        Rig r(0.05);
        r.port.shortWrites(1);
        r.port.stuck(true);
        QVERIFY_THROWS_EXCEPTION(OMVPTimeoutException,
                                 r.transport.send_packet(OMVPOpcode::PROTO_SYNC, 0, 0));
    }

    // With simulated drops, an ACK can be lost on its own (its packet arrived, the ACK didn't).
    void simulatedDropsLoseAcks()
    {
        Rig r(0.2, 0.5);
        for (int i = 0; i < 200; ++i) {
            r.port.inject(pkt(0, 2, OMVPFlags::EVENT | OMVPFlags::ACK_REQ, OMVPOpcode::CHANNEL_EVENT));
        }
        while (r.transport.recv_packet(true).isValid()) {
        }
        const qsizetype acks = r.port.sent().count(QByteArray("\xAA\xD5", 2));
        QVERIFY(acks > 0);
        QVERIFY(acks < r.events.size());
    }

    // Packets with an opcode the library doesn't know are logged by number.
    void logsUnknownOpcodes()
    {
        QStringList lines;
        enableTestLogging(true);
        OMVDebug::setSink([&lines](const QString &l) { lines.append(l); });
        Rig r;
        r.port.inject(pkt(0, 0, OMVPFlags::EVENT, 0xEE));
        r.transport.recv_packet(true);
        QVERIFY(lines.join(QString()).contains(QStringLiteral("0xEE")));
        // Flag bits the library doesn't know are logged by number too.
        r.port.inject(pkt(0, 0, OMVPFlags::EVENT | 0x40, OMVPOpcode::SYS_EVENT));
        r.port.inject(pkt(0, 0, 0x40, OMVPOpcode::SYS_EVENT));
        r.transport.recv_packet(true);
        QVERIFY(lines.join(QString()).contains(QStringLiteral("flags=0x40")));
    }

    // Half a header waits for the rest.
    void waitsForTheRestOfAHeader()
    {
        Rig r;
        const QByteArray p = pkt(0, 2, 0, 0x25, QByteArray("whole"));
        r.port.inject(p.left(5));
        QVERIFY(!r.transport.recv_packet(true).isValid());
        r.port.inject(p.mid(5));
        QCOMPARE(r.transport.recv_packet().toByteArray(), QByteArray("whole"));
    }

    // Polling with no time at all returns nothing without reading.
    void pollingWithoutTime()
    {
        Rig r;
        QVERIFY(!r.transport.recv_packet(true, false, 0).isValid());
    }

#ifdef Q_OS_WIN
    // A keep-alive the port won't take, and whose byte then never drains, times out.
    void stuckKeepAlivesTimeOut()
    {
        Rig r(0.05);
        r.port.setReliable(false);
        r.port.zeroWrites(1);
        r.port.stuck(true);
        QVERIFY_THROWS_EXCEPTION(OMVPTimeoutException, r.transport.recv_packet());
        // One the port takes later, once it has drained, is fine.
        Rig later(0.05);
        later.port.setReliable(false);
        later.port.zeroWrites(1);
        QVERIFY_THROWS_EXCEPTION(OMVPTimeoutException, later.transport.recv_packet()); // no reply
    }
#endif

    // Without CRCs or sequence numbers, whatever arrives is taken as it is.
    void withoutCrcOrSequence()
    {
        FakePort port;
        OMVTransport t(&port, false, false, 4082, 0.2, [](uint8_t, uint16_t) {}, 0.0);
        port.inject(pkt(9, 2, 0, 0x25, QByteArray("raw"), false));
        QCOMPARE(t.recv_packet().toByteArray(), QByteArray("raw"));
        QCOMPARE(t.stats.sequence, 0u);
    }

    // A retransmission of the packet we're waiting for is that packet; one that isn't, and
    // doesn't ask for an ACK, is dropped quietly.
    void retransmissions()
    {
        Rig r;
        r.port.inject(pkt(4, 2, OMVPFlags::RTX, 0x25, QByteArray("old")));
        r.port.inject(pkt(0, 2, OMVPFlags::RTX | OMVPFlags::ACK_REQ, 0x25, QByteArray("again")));
        QCOMPARE(r.transport.recv_packet().toByteArray(), QByteArray("again"));
        QCOMPARE(r.port.sent(), pkt(0, 2, OMVPFlags::ACK, 0x25));
    }

    // A response for the right command on the wrong channel isn't the answer.
    void staleByChannel()
    {
        Rig r;
        r.port.inject(pkt(0, 3, 0, 0x25, QByteArray("other")));
        r.port.inject(pkt(1, 2, 0, 0x25, QByteArray("mine")));
        QCOMPARE(r.transport.recv_packet(false, false, -1, 0x25, 2).toByteArray(), QByteArray("mine"));
    }

    // A NAK without a status is a failure with status 0.
    void nakWithoutAStatus()
    {
        Rig r;
        r.port.inject(pkt(0, 0, OMVPFlags::NAK, 0x10));
        QVERIFY_THROWS_EXCEPTION(OMVPException, r.transport.recv_packet());
    }

    // A packet whose payload is still on its way waits for the rest.
    void waitsForTheRestOfAPayload()
    {
        Rig r;
        const QByteArray p = pkt(0, 2, 0, 0x25, QByteArray("a whole payload"));
        r.port.inject(p.left(14));
        QVERIFY(!r.transport.recv_packet(true).isValid());
        r.port.inject(p.mid(14));
        QCOMPARE(r.transport.recv_packet().toByteArray(), QByteArray("a whole payload"));
    }

    // With fragment logging off, fragments aren't logged -- but a rejected one still is.
    void fragmentLogging()
    {
        enableTestLogging(true);
        QStringList lines;
        OMVDebug::setSink([&lines](const QString &l) { lines.append(l); });
        OMVTransport::setFragmentLoggingEnabled(false);
        Rig r;
        r.transport.set_max_message_size(10);
        r.port.inject(pkt(0, 3, OMVPFlags::FRAGMENT, 0x26, QByteArray(8, 'a')));
        r.port.inject(pkt(1, 3, OMVPFlags::FRAGMENT, 0x26, QByteArray(8, 'b')));
        r.port.inject(pkt(2, 3, 0, 0x26, QByteArray("ok")));
        QCOMPARE(r.transport.recv_packet().toByteArray(), QByteArray("ok"));
        const QString log = lines.join(QString());
        QVERIFY(log.contains(QStringLiteral("Rjct1")));
        QCOMPARE(log.count(QStringLiteral("FRAG")), 1); // only the rejected one
        OMVTransport::setFragmentLoggingEnabled(true);
    }

    // No port at all.
    void withoutAPort()
    {
        OMVTransport t(nullptr, true, true, 4082, 0.2, [](uint8_t, uint16_t) {}, 0.0);
        QVERIFY_THROWS_EXCEPTION(OMVPException, t.send_packet(0x00, 0, 0));
        QVERIFY_THROWS_EXCEPTION(OMVPException, t.recv_packet());
    }

    // A partly written packet whose rest drains in a moment is fine.
    void slowWritesDrain()
    {
        Rig r;
        for (int looks : {1, 2}) {
            r.port.clearSent();
            r.port.shortWrites(1);
            r.port.drainAfter(looks);
            r.transport.send_packet(OMVPOpcode::PROTO_SYNC, 0, 0);
            QCOMPARE(r.port.sent(), pkt(0, 0, 0, OMVPOpcode::PROTO_SYNC));
        }
    }

    // A SYNC reply is taken whatever its sequence: it's what resets the sequence.
    void syncRepliesIgnoreTheSequence()
    {
        Rig r;
        r.port.inject(pkt(42, 0, OMVPFlags::ACK, OMVPOpcode::PROTO_SYNC));
        QCOMPARE(r.transport.recv_packet().toBool(), true);
        QCOMPARE(r.transport.stats.sequence, 0u);
    }

    // The packet log on, with the debug output it goes to off: nothing comes out.
    void packetLogWithoutDebugOutput()
    {
        QStringList lines;
        OMVDebug::setSink([&lines](const QString &l) { lines.append(l); });
        OMVDebug::setEnabled(false);
        OMVTransport::setLoggingEnabled(true);
        Rig r;
        r.transport.send_packet(OMVPOpcode::PROTO_SYNC, 0, 0);
        QVERIFY(lines.isEmpty());
        enableTestLogging();
    }
};

QTEST_GUILESS_MAIN(TestTransport)
#include "tst_transport.moc"
