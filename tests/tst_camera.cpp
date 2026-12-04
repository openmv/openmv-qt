/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2025-2026 OpenMV, LLC.
 *
 * OMVCamera end to end against the simulated camera: the handshake, scripts, frames, channels,
 * events, and recovery from lost, corrupted and stale packets.
 */

#include "fakedevice.h"
#include "fakeport.h"
#include "testlog.h"
#include "omv_camera.h"
#include "omv_constants.h"
#include "omv_debug.h"
#include "omv_exceptions.h"
#include "omv_image.h"
#include "omv_transport.h"

#include <QtCore/QBuffer>
#include <QtCore/QElapsedTimer>
#include <QtCore/QPointer>
#include <QtGui/QImage>
#include <QtTest/QtTest>

using namespace omv;

namespace {

QByteArray jpeg(int w, int h)
{
    QImage img(w, h, QImage::Format_RGB32);
    img.fill(Qt::blue);
    QByteArray bytes;
    QBuffer buf(&bytes);
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, "JPG");
    return bytes;
}

QByteArray u32s(std::initializer_list<uint32_t> values)
{
    QByteArray b;
    for (uint32_t v : values) {
        for (int i = 0; i < 4; ++i) {
            b.append(char((v >> (8 * i)) & 0xFF));
        }
    }
    return b;
}

QByteArray u64(quint64 v)
{
    QByteArray b;
    for (int i = 0; i < 8; ++i) {
        b.append(char((v >> (8 * i)) & 0xFF));
    }
    return b;
}

} // namespace

// The camera (and, on a failed handshake, the port it deletes) under test.
struct Rig
{
    FakeDevice dev;
    QPointer<FakePort> port;
    OMVCamera cam;

    explicit Rig(bool ack = false, int maxPayload = 4096)
        : port(new FakePort(&dev)),
          cam(port, true, true, ack, true, 0.3, 3, maxPayload, 0.0) {}

    ~Rig() { cam.disconnect(); delete port; }

    const FakeDevice::Ioctl *lastIoctl(uint32_t cmd) const
    {
        for (qsizetype i = dev.ioctls.size() - 1; i >= 0; --i) {
            if (dev.ioctls.at(i).cmd == cmd) {
                return &dev.ioctls.at(i);
            }
        }
        return nullptr;
    }
};

class TestCamera : public QObject
{
    Q_OBJECT

private slots:
    void init()
    {
        enableTestLogging();
    }

    void cleanup()
    {
        OMVDebug::setEnabled(false);
        OMVDebug::setSink(nullptr);
    }

    void connectNegotiatesAndReadsSystemInfo()
    {
        Rig r;
        r.cam.connect();
        QVERIFY(r.cam.isConnected());

        // Caps: ACK off as requested, payload capped to what both sides take.
        QVERIFY(!r.dev.ack);
        QCOMPARE(r.dev.maxPayload, uint16_t(4082));

        const QVariantMap info = r.cam.cachedSystemInfo();
        QCOMPARE(info.value("firmware_version").toList(), QVariantList({6, 0, 0}));
        QCOMPARE(info.value("protocol_version").toList(), QVariantList({1, 0, 2}));
        QCOMPARE(info.value("usb_vid").toUInt(), 0x37C5u);
        QCOMPARE(info.value("usb_pid").toUInt(), 0x1206u);
        QCOMPARE(info.value("pmu_eventcnt").toUInt(), 1u);
        QVERIFY(info.value("wifi_present").toBool());
        QVERIFY(info.value("eth_present").toBool());
        QVERIFY(!info.value("bt_present").toBool());
        QCOMPARE(info.value("stream_buffer_size_kb").toUInt(), 600u);

        const QString text = r.cam.systemInfoString();
        QVERIFY(text.contains("Firmware version: 6.0.0"));
        QVERIFY(text.contains("USB ID: 37C5:1206"));
        QVERIFY(text.contains("CSI0: 0x7936"));
        QVERIFY(text.contains("Profiler: Not available"));

        QVERIFY(r.cam.hasChannel("stream"));
        QVERIFY(!r.cam.hasChannel("profile"));
        QVERIFY(r.cam.hostStats().value("sent").toUInt() > 0);
        QVERIFY(r.cam.streamingResolution().isValid());
    }

    void disconnectedCameraRefusesCommands()
    {
        Rig r;
        QVERIFY(!r.cam.isConnected());
        QVERIFY(r.cam.hostStats().isEmpty());
        r.cam.pollEvents(); // no transport: a no-op
        QVERIFY_THROWS_EXCEPTION(OMVPException, r.cam.readStatus());
    }

    void connectFailsCleanlyWhenTheCameraIsSilent()
    {
        Rig r;
        r.dev.silent = true;
        QVERIFY_THROWS_EXCEPTION(OMVPTimeoutException, r.cam.connect());
        QVERIFY(!r.cam.isConnected());
        QVERIFY(r.port.isNull()); // a failed handshake gives up on (and deletes) the port
    }

    void smallerPayloadsFragment()
    {
        Rig r(false, 64);
        r.cam.connect();
        QCOMPARE(r.dev.maxPayload, uint16_t(64));

        const QByteArray text(1000, 'x');
        r.dev.channel(FakeDevice::STDOUT).data = text;
        QCOMPARE(r.cam.readStdout(), QString::fromLatin1(text));

        const QString script(500, QLatin1Char('y'));
        r.cam.exec(script); // written in max_payload-sized chunks
        QCOMPARE(r.dev.executed.last(), script);
    }

    void execAndStop()
    {
        Rig r;
        r.cam.connect();
        QVERIFY(!r.cam.scriptRunning(true));

        r.cam.exec("print('hello')");
        QCOMPARE(r.dev.executed, QStringList({"print('hello')"}));
        QVERIFY(r.cam.scriptRunning(true));
        QVERIFY(r.cam.scriptRunning()); // from the cached event state

        r.cam.stop();
        QCOMPARE(r.dev.stops, 1);
        QVERIFY(!r.cam.scriptRunning(true));
    }

    void readStdout()
    {
        Rig r;
        r.cam.connect();
        QVERIFY(r.cam.readStdout().isEmpty());
        r.dev.channel(FakeDevice::STDOUT).data = "hello\n";
        QCOMPARE(r.cam.readStdout(), QStringLiteral("hello\n"));
        QVERIFY(r.cam.readStdout().isEmpty()); // drained
    }

    void readJpegFrame()
    {
        Rig r;
        r.cam.connect();
        r.cam.streaming(true);
        QVERIFY(r.dev.streaming);

        r.dev.setFrame(FakeDevice::frame(16, 8, PIXFORMAT_JPEG, jpeg(16, 8), true, 42.5f));
        OMVFrame f;
        QVERIFY(r.cam.readFrame(f));
        QCOMPARE(f.width, 16);
        QCOMPARE(f.height, 8);
        QCOMPARE(f.format, PIXFORMAT_JPEG);
        QVERIFY(f.has_fps);
        QCOMPARE(f.fps, 42.5f);
        QCOMPARE(f.image.size(), QSize(16, 8));
        QVERIFY(!r.dev.channel(FakeDevice::STREAM_CH).locked); // unlocked again
    }

    void readRawFrameWithoutFps()
    {
        Rig r;
        r.cam.connect();
        // A 160x120 RGB565 frame is ~38 KB: it comes back as ten fragments.
        r.dev.setFrame(FakeDevice::frame(160, 120, PIXFORMAT_RGB565, QByteArray(160 * 120 * 2, 0x1F), false));
        OMVFrame f;
        QVERIFY(r.cam.readFrame(f));
        QVERIFY(!f.has_fps);
        QCOMPARE(f.image.size(), QSize(160, 120));
        QCOMPARE(f.raw_size, 160 * 120 * 2);
    }

    void readFrameEdgeCases()
    {
        Rig r;
        r.cam.connect();
        OMVFrame f;

        r.dev.setFrame(QByteArray(20, '\0')); // just a header: no frame
        QVERIFY(!r.cam.readFrame(f));

        r.dev.setFrame(FakeDevice::frame(4, 4, PIXFORMAT_GRAYSCALE, QByteArray(3, '\0'))); // short
        QVERIFY(!r.cam.readFrame(f));

        r.dev.setFrame(FakeDevice::frame(4, 4, PIXFORMAT_GRAYSCALE, QByteArray(16, '\0')));
        r.dev.lockBusy = true; // the camera is mid-capture
        QVERIFY(!r.cam.readFrame(f));
        r.dev.lockBusy = false;
        QVERIFY(r.cam.readFrame(f));
    }

    // In RAW mode a frame too big for the stream buffer arrives as JPEG; the camera is asked for a
    // smaller raw resolution and the JPEG is thrown away.
    void rawModeAdjustsTheResolution()
    {
        Rig r;
        r.cam.connect();
        r.cam.streaming(true, true, QSize(4000, 3000));
        const FakeDevice::Ioctl *cfg = r.lastIoctl(OMVPChannelIOCTL::STREAM_RAW_CFG);
        QVERIFY(cfg);
        QCOMPARE(cfg->args, QList<uint32_t>({4000, 3000}));
        QVERIFY(r.cam.rawStreamingState());
        QVERIFY(r.cam.streamingEnabledState());

        r.dev.ioctls.clear();
        r.dev.setFrame(FakeDevice::frame(16, 8, PIXFORMAT_JPEG, jpeg(16, 8)));
        OMVFrame f;
        QVERIFY(!r.cam.readFrame(f));
        QVERIFY(r.lastIoctl(OMVPChannelIOCTL::STREAM_RAW_CFG));

        // Each raw format re-fits the resolution to the stream buffer.
        for (uint32_t fmt : {PIXFORMAT_GRAYSCALE, PIXFORMAT_BINARY, PIXFORMAT_ARGB8}) {
            const int bpp = fmt == PIXFORMAT_ARGB8 ? 4 : 1;
            QByteArray px = fmt == PIXFORMAT_BINARY ? QByteArray(4 * 2, '\0') : QByteArray(32 * 2 * bpp, '\0');
            r.dev.setFrame(FakeDevice::frame(32, 2, fmt, px));
            QVERIFY(r.cam.readFrame(f));
        }
    }

    void streamingIoctls()
    {
        Rig r;
        r.cam.connect();
        r.cam.streaming(false, false);
        QCOMPARE(r.lastIoctl(OMVPChannelIOCTL::STREAM_RAW_CTRL)->args, QList<uint32_t>({0}));
        QCOMPARE(r.lastIoctl(OMVPChannelIOCTL::STREAM_CTRL)->args, QList<uint32_t>({0}));
        QVERIFY(!r.cam.streamingEnabledState());

        r.cam.setStreamSource(0x7936); // protocol 1.0.2 has STREAM_SOURCE
        QCOMPARE(r.lastIoctl(OMVPChannelIOCTL::STREAM_SOURCE)->args, QList<uint32_t>({0x7936}));
    }

    void olderProtocolsSkipNewerCommands()
    {
        Rig r;
        r.dev.protocolVersion[2] = 0; // 1.0.0: no STREAM_SOURCE, no SYS_MEMORY
        r.cam.connect();
        r.dev.ioctls.clear();
        r.cam.setStreamSource(0x7936);
        QVERIFY(r.dev.ioctls.isEmpty());
        QVERIFY(r.cam.memoryStats().isEmpty());
    }

    void memoryAndDeviceStats()
    {
        Rig r;
        r.cam.connect();
        const QVariantList mem = r.cam.memoryStats();
        QCOMPARE(mem.size(), 2);
        QCOMPARE(mem.at(0).toMap().value("mem_type").toString(), QStringLiteral("gc"));
        QCOMPARE(mem.at(1).toMap().value("mem_type").toString(), QStringLiteral("uma"));
        QCOMPARE(mem.at(1).toMap().value("peak").toUInt(), 700u);

        const QVariantMap stats = r.cam.deviceStats();
        QCOMPARE(stats.value("sent").toUInt(), 10u);
        QCOMPARE(stats.value("max_ack_queue_depth").toUInt(), 80u);
    }

    void customChannels()
    {
        Rig r;
        r.dev.addChannel(5, "data", FakeDevice::READ | FakeDevice::WRITE);
        r.cam.connect();

        QVERIFY(r.cam.channelWrite("data", "xyz"));
        QCOMPARE(r.dev.channel(5).data, QByteArray("xyz"));
        QCOMPARE(r.cam.channelSize("data"), qsizetype(3));
        QCOMPARE(r.cam.channelRead("data"), QByteArray("xyz"));
        QCOMPARE(r.cam.channelRead("data", 2), QByteArray("xy"));

        QVERIFY(!r.cam.channelWrite("nope", "x"));
        QCOMPARE(r.cam.channelSize("nope"), qsizetype(0));
        QVERIFY(r.cam.channelRead("nope").isEmpty());
    }

    // A dynamic channel shadows a built-in one of the same name (the WiFi debug agent's "stdin").
    void dynamicChannelsShadowBuiltins()
    {
        Rig r;
        r.dev.addChannel(9, "stdin", FakeDevice::WRITE | FakeDevice::EXEC | FakeDevice::DYNAMIC);
        r.dev.addChannel(10, "imu", FakeDevice::READ | FakeDevice::DYNAMIC).data = "cbor";
        r.dev.addChannel(11, "empty", FakeDevice::READ | FakeDevice::DYNAMIC);
        r.cam.connect();

        r.cam.exec("x = 1");
        QCOMPARE(r.lastIoctl(OMVPChannelIOCTL::STDIN_EXEC)->channel, uint8_t(9));

        // Script-published channels, but not the agent's shadow of stdin.
        const QVariantList dyn = r.cam.readDynamicChannels();
        QCOMPARE(dyn.size(), 2);
        QCOMPARE(dyn.at(0).toMap().value("name").toString(), QStringLiteral("imu"));
        QCOMPARE(dyn.at(0).toMap().value("data").toByteArray(), QByteArray("cbor"));
        QVERIFY(dyn.at(1).toMap().value("data").toByteArray().isEmpty());
    }

    void profiler()
    {
        Rig r;
        FakeDevice::Channel &p = r.dev.addChannel(4, "profile", FakeDevice::READ | FakeDevice::LOCK);
        // One PMU counter: <5I2Q1QI> = 48 bytes a record.
        QByteArray rec = u32s({0x08000100, 0x08000200, 7, 1, 9}) + u64(100) + u64(2000) + u64(55) + u32s({0});
        p.data = rec + rec;
        p.shape = {2, uint32_t(rec.size())};
        r.cam.connect();

        r.cam.profilerReset();
        r.cam.profilerMode(true);
        r.cam.profilerEventType(0, 0x11);
        QVERIFY(r.lastIoctl(OMVPChannelIOCTL::PROFILE_RESET));
        QCOMPARE(r.lastIoctl(OMVPChannelIOCTL::PROFILE_MODE)->args, QList<uint32_t>({1}));
        QCOMPARE(r.lastIoctl(OMVPChannelIOCTL::PROFILE_SET_EVENT)->args, QList<uint32_t>({0, 0x11}));

        const QVariantList records = r.cam.readProfile();
        QCOMPARE(records.size(), 2);
        const QVariantMap first = records.first().toMap();
        QCOMPARE(first.value("address").toUInt(), 0x08000100u);
        QCOMPARE(first.value("call_count").toUInt(), 7u);
        QCOMPARE(first.value("total_cycles").toULongLong(), 2000ull);
        QCOMPARE(first.value("events").toList().size(), 1);

        p.shape = {0, 48}; // nothing recorded
        QVERIFY(r.cam.readProfile().isEmpty());
        p.shape.clear();   // no shape
        QVERIFY(r.cam.readProfile().isEmpty());
        p.shape = {4, 48}; // claims more than it holds: a short read
        QVERIFY(r.cam.readProfile().isEmpty());
        r.dev.lockBusy = true;
        QVERIFY(r.cam.readProfile().isEmpty());
    }

    void withoutAProfilerProfilingIsANoOp()
    {
        Rig r;
        r.cam.connect();
        r.cam.profilerReset();
        r.cam.profilerMode(false);
        r.cam.profilerEventType(1, 2);
        QVERIFY(r.cam.readProfile().isEmpty());
        QVERIFY(r.dev.ioctls.isEmpty());
    }

    void events()
    {
        Rig r;
        r.cam.connect();

        // A frame-ready event marks a frame as waiting without a poll.
        r.port->inject(r.dev.emitEvent(FakeDevice::STREAM_CH, 0xFFFF));
        r.cam.pollEvents();
        QVERIFY(r.cam.frameReady(true));
        QCOMPARE(r.cam.frameReadyAndScriptRunning().first, true);

        // A channel registered at runtime is picked up on the next poll.
        r.dev.addChannel(12, "late", FakeDevice::READ);
        r.port->inject(r.dev.emitEvent(0, OMVPEventType::CHANNEL_REGISTERED));
        r.cam.pollEvents();
        r.cam.readStatus();
        QVERIFY(r.cam.hasChannel("late"));

        // Events on unknown channels, and unknown system events, are logged and ignored.
        r.port->inject(r.dev.emitEvent(77, 1));
        r.port->inject(r.dev.emitEvent(0, 0x99));
        r.cam.pollEvents();

        const QVariantList counts = r.cam.channelEventCounts();
        QVERIFY(!counts.isEmpty());
        bool streamCounted = false;
        for (const QVariant &c : counts) {
            const QVariantMap m = c.toMap();
            if (m.value("name") == "stream") {
                streamCounted = m.value("events").toUInt() == 1;
            }
        }
        QVERIFY(streamCounted);
    }

    // After a soft reboot the camera has forgotten the session: the next command resyncs first.
    void softRebootResyncs()
    {
        Rig r;
        r.cam.connect();
        const int syncs = r.dev.opcodes.count(OMVPOpcode::PROTO_SYNC);
        r.port->inject(r.dev.emitEvent(0, OMVPEventType::SOFT_REBOOT));
        r.cam.pollEvents();
        r.cam.readStatus();
        QCOMPARE(r.dev.opcodes.count(OMVPOpcode::PROTO_SYNC), syncs + 1);
    }

    // A soft reboot the camera doesn't announce (stopping main.py after a cold boot) puts it back
    // on its defaults: ACKs on and, on an N6, 8 KB fragments the host would reject as oversized.
    // Its sequence restarts too, so the next command -- here a stdout poll, whose failures are
    // otherwise swallowed -- is NAKed; that must resync before the next command, not just carry
    // on with mismatched caps until a fragmented frame read times out.
    void unannouncedSoftRebootResyncs()
    {
        Rig r;
        r.dev.defaultMaxPayload = 8178;
        r.cam.connect();
        QVERIFY(!r.dev.ack);
        QCOMPARE(r.dev.maxPayload, 4096);

        r.dev.setFrame(FakeDevice::frame(64, 64, PIXFORMAT_GRAYSCALE, QByteArray(64 * 64, 'x')));
        r.dev.softReboot();
        QVERIFY(r.cam.readStdout().isEmpty()); // NAKed: reads as empty
        r.dev.opcodes.clear();
        OMVFrame f;
        QVERIFY(r.cam.readFrame(f));
        QCOMPARE(f.image.size(), QSize(64, 64));
        // Resynced first, then one read: not a failed read (a 3 s timeout in the IDE) and a retry.
        QCOMPARE(r.dev.opcodes.first(), uint8_t(OMVPOpcode::PROTO_SYNC));
        QCOMPARE(r.dev.opcodes.count(OMVPOpcode::PROTO_SYNC), 1);
        QCOMPARE(r.dev.opcodes.count(OMVPOpcode::CHANNEL_READ), 1);
        QVERIFY(!r.dev.ack);
        QCOMPARE(r.dev.maxPayload, 4096);
    }

    // Without events the IDE polls, and the frame/script state comes from CHANNEL_POLL.
    void pollingWithoutEvents()
    {
        FakeDevice dev;
        FakePort *port = new FakePort(&dev);
        OMVCamera cam(port, true, true, false, false, 0.3, 3, 4096, 0.0);
        cam.connect();
        QVERIFY(!dev.events);
        dev.setFrame(FakeDevice::frame(2, 2, PIXFORMAT_GRAYSCALE, QByteArray(4, '\0')));
        QVERIFY(cam.frameReady());
        QVERIFY(!cam.frameReady(true)); // without events there's no event state to report
        QVERIFY(!cam.scriptRunning());
        QCOMPARE(cam.frameReadyAndScriptRunning(), qMakePair(true, false));
        cam.stop(); // without events a stop expects a resync
        cam.readStatus();
        cam.disconnect();
        delete port;
    }

    void ackModeWorks()
    {
        Rig r(true);
        r.cam.connect();
        QVERIFY(r.dev.ack);
        r.dev.channel(FakeDevice::STDOUT).data = "acked";
        QCOMPARE(r.cam.readStdout(), QStringLiteral("acked"));
    }

    void recoversFromALostResponse()
    {
        Rig r;
        r.cam.connect();
        r.dev.dropResponses = 1;
        QCOMPARE(r.cam.deviceStats().value("sent").toUInt(), 10u); // resynced and retried
    }

    void recoversFromACorruptedResponse()
    {
        Rig r;
        r.cam.connect();
        r.dev.corruptResponses = 1;
        QCOMPARE(r.cam.memoryStats().size(), 2);
        r.dev.corruptHeaders = 1;
        QCOMPARE(r.cam.memoryStats().size(), 2);
    }

    void ignoresStaleAndDuplicateResponses()
    {
        Rig r;
        r.cam.connect();
        r.dev.addChannel(5, "data", FakeDevice::READ).data = "fresh";
        r.cam.readStatus();
        r.dev.staleResponses = 1;
        r.dev.duplicateResponses = 1;
        QVERIFY(r.cam.readStatus().contains("stream"));
        QCOMPARE(r.cam.deviceStats().value("sent").toUInt(), 10u);
    }

    void recoversFromANak()
    {
        Rig r;
        r.cam.connect();
        r.dev.nakNext = 1;
        r.dev.nakStatus = OMVPStatus::INVALID;
        QCOMPARE(r.cam.deviceStats().value("sent").toUInt(), 10u);
    }

    // A lost frame is skipped, not an error: the next poll reads the next frame.
    void lostFramesAreSkipped()
    {
        Rig r;
        r.cam.connect();
        r.dev.setFrame(FakeDevice::frame(4, 4, PIXFORMAT_GRAYSCALE, QByteArray(16, '\0')));
        r.dev.dropOpcode = OMVPOpcode::CHANNEL_READ;
        r.dev.dropOpcodeCount = 2; // the read and its retry are both lost
        OMVFrame f;
        QVERIFY(!r.cam.readFrame(f));
        QVERIFY(r.cam.isConnected());
        QVERIFY(r.cam.readFrame(f));
    }

    // A size query that fails reads as empty rather than tearing the session down.
    void failedSizeQueriesReadAsEmpty()
    {
        Rig r;
        r.cam.connect();
        r.dev.channel(FakeDevice::STDOUT).data = "lost";
        r.dev.dropResponses = 1;
        QVERIFY(r.cam.readStdout().isEmpty());
        QVERIFY(r.cam.isConnected());
    }

    void resetAndBoot()
    {
        {
            Rig r;
            r.cam.connect();
            r.cam.reset();
            QVERIFY(r.dev.resetRequested);
            QVERIFY(!r.cam.isConnected());
        }
        {
            Rig r;
            r.cam.connect();
            r.cam.boot();
            QVERIFY(r.dev.bootRequested);
        }
        {
            Rig r;
            r.dev.bootloaderVersion[2] = 1; // 1.0.1 can wedge on SYS_BOOT: it gets a reset
            r.cam.connect();
            r.cam.boot();
            QVERIFY(r.dev.resetRequested);
            QVERIFY(!r.dev.bootRequested);
        }
    }

    // Connecting again on the same OMVCamera reads the versions afresh, not twice over.
    void reconnect()
    {
        Rig r;
        r.cam.connect();
        r.cam.connect();
        QCOMPARE(r.cam.cachedSystemInfo().value("firmware_version").toList(), QVariantList({6, 0, 0}));
        QVERIFY(r.cam.systemInfoString().contains("Firmware version: 6.0.0"));
    }

    void printSystemInfo()
    {
        QStringList lines;
        enableTestLogging(true);
        OMVDebug::setSink([&lines](const QString &l) { lines.append(l); });
        Rig r;
        r.cam.connect();
        lines.clear();
        r.cam.printSystemInfo();
        QVERIFY(lines.size() > 5);
    }

    // Replies too short for what they should hold are errors, not garbage.
    void malformedRepliesThrow()
    {
        Rig r;
        r.cam.connect();
        r.dev.replyWith[OMVPOpcode::CHANNEL_SIZE] = QByteArray("ab");
        QVERIFY_THROWS_EXCEPTION(OMVPException, r.cam.channelSize(QStringLiteral("stdout")));
        r.dev.replyWith[OMVPOpcode::CHANNEL_POLL] = QByteArray("ab");
        QVERIFY_THROWS_EXCEPTION(OMVPException, r.cam.readStatus());
        r.dev.replyWith[OMVPOpcode::PROTO_STATS] = QByteArray(8, '\0');
        QVERIFY_THROWS_EXCEPTION(OMVPException, r.cam.deviceStats());
        r.dev.replyWith[OMVPOpcode::SYS_MEMORY] = QByteArray("ab");
        QVERIFY_THROWS_EXCEPTION(OMVPException, r.cam.memoryStats());
        r.dev.replyWith[OMVPOpcode::PROTO_GET_CAPS] = QByteArray("ab");
        QVERIFY_THROWS_EXCEPTION(OMVPException, r.cam.updateCapabilities());
        r.dev.replyWith[OMVPOpcode::PROTO_VERSION] = QByteArray(8, '\0');
        QVERIFY_THROWS_EXCEPTION(OMVPException, r.cam.systemInfo());
        r.dev.replyWith[OMVPOpcode::SYS_INFO] = QByteArray(8, '\0');
        QVERIFY_THROWS_EXCEPTION(OMVPException, r.cam.systemInfo());
    }

    // SYS_MEMORY that claims more pools than it carries yields the ones it has.
    void truncatedMemoryStats()
    {
        Rig r;
        r.cam.connect();
        QByteArray p(4, '\0');
        p[0] = char(3);                              // three entries...
        p.append(QByteArray(24, '\0'));              // ...but only one
        r.dev.replyWith[OMVPOpcode::SYS_MEMORY] = p;
        QCOMPARE(r.cam.memoryStats().size(), 1);
    }

    // An empty channel list (a camera mid-reboot) leaves no channels: commands that need one
    // quietly do nothing.
    void missingChannels()
    {
        Rig r;
        r.cam.connect();
        r.dev.replyWith[OMVPOpcode::CHANNEL_LIST] = QByteArray();
        r.cam.exec(QStringLiteral("print(1)")); // refreshes the (now empty) list; no stdin
        QVERIFY(r.dev.executed.isEmpty());
        QVERIFY(!r.cam.hasChannel(QStringLiteral("stdout")));
        r.cam.streaming(true);
        QVERIFY(!r.dev.streaming);
        QVERIFY(r.cam.readStdout().isEmpty());
        OMVFrame f;
        QVERIFY(!r.cam.readFrame(f));
    }

    // A second, built-in channel with a name already taken doesn't replace the first.
    void duplicateBuiltinNamesKeepTheFirst()
    {
        Rig r;
        r.dev.channel(FakeDevice::STDOUT).data = "first";
        r.dev.addChannel(9, "stdout", FakeDevice::READ).data = "second";
        r.cam.connect();
        QCOMPARE(r.cam.readStdout(), QStringLiteral("first"));
    }

    // Channels registered by the script are picked up on next use.
    void registeredChannelsArePickedUp()
    {
        Rig r;
        r.cam.connect();
        r.dev.addChannel(6, "late", FakeDevice::READ | FakeDevice::DYNAMIC).data = "x";
        r.port->inject(r.dev.emitEvent(0, OMVPEventType::CHANNEL_REGISTERED));
        r.cam.pollEvents();
        r.cam.streaming(true); // looks a channel up: the list is refreshed first
        QVERIFY(r.cam.hasChannel(QStringLiteral("late")));

        r.dev.addChannel(7, "later", FakeDevice::READ | FakeDevice::DYNAMIC).data = "y";
        r.port->inject(r.dev.emitEvent(0, OMVPEventType::CHANNEL_REGISTERED));
        r.cam.pollEvents();
        QCOMPARE(r.cam.readDynamicChannels().size(), 2);
        QCOMPARE(r.cam.channelEventCounts().size(), 6); // 0-3, 6 and 7
    }

    void disconnectedCamerasDontAsk()
    {
        FakeDevice dev;
        FakePort *port = new FakePort(&dev);
        OMVCamera cam(port, true, true, false, true, 0.3, 3, 4096, 0.0);
        QVERIFY(cam.memoryStats().isEmpty()); // no protocol version known: unsupported
        cam.setStreamSource(1);
        QVERIFY(dev.opcodes.isEmpty());       // nothing was sent
        delete port;
    }

    void connectGivesUp()
    {
        {
            Rig r;
            r.cam.setConnectTimeout(1);
            r.dev.dropOpcode = OMVPOpcode::PROTO_SYNC; // the first attempt waits out its timeout
            r.dev.dropOpcodeCount = 1;
            QVERIFY_THROWS_EXCEPTION(OMVPTimeoutException, r.cam.connect());
        }
        {
            Rig r;
            r.port->close();
            QVERIFY_THROWS_EXCEPTION(OMVPTimeoutException, r.cam.connect());
        }
    }

    // A lost SYNC is retried, and events that arrive during the handshake are handled.
    void handshakeRetriesAndHandlesEvents()
    {
        Rig r;
        r.dev.dropOpcode = OMVPOpcode::PROTO_SYNC;
        r.dev.dropOpcodeCount = 1;
        r.dev.queueEvent(0, OMVPEventType::CHANNEL_REGISTERED);
        r.cam.connect();
        QVERIFY(r.cam.isConnected());
    }

    // Exceptions from the port that aren't protocol errors still come out as protocol errors.
    void portExceptionsBecomeProtocolErrors()
    {
        Rig r;
        r.cam.connect();
        r.port->throwOnWrite(1);
        QVERIFY_THROWS_EXCEPTION(OMVPException, r.cam.memoryStats());
        r.port->throwOnWrite(2);
        QVERIFY_THROWS_EXCEPTION(OMVPException, r.cam.memoryStats());
        r.port->throwOnWrite(0);
    }

    // Disconnecting waits a moment for unsent bytes, but not forever.
    void disconnectDoesntWaitForever()
    {
        Rig r;
        r.cam.connect();
        r.port->stuck(true);
        QElapsedTimer t;
        t.start();
        r.cam.disconnect();
        QVERIFY(t.elapsed() < 3000);
        r.port->stuck(false);
    }

    // A frame that comes back short is skipped.
    void shortFramesAreSkipped()
    {
        Rig r;
        r.cam.connect();
        r.dev.setFrame(FakeDevice::frame(4, 4, PIXFORMAT_GRAYSCALE, QByteArray(16, '\0')));
        r.dev.shortReads = 1;
        OMVFrame f;
        QVERIFY(!r.cam.readFrame(f));
        QVERIFY(r.cam.readFrame(f));
    }

    // Raw PNG streaming sizes the stream to the buffer, like JPEG.
    void rawPngStreaming()
    {
        Rig r;
        r.cam.connect();
        r.cam.streaming(true, true);
        QImage img(8, 8, QImage::Format_RGB32);
        img.fill(Qt::red);
        QByteArray png;
        QBuffer buf(&png);
        buf.open(QIODevice::WriteOnly);
        img.save(&buf, "PNG");
        r.dev.setFrame(FakeDevice::frame(8, 8, PIXFORMAT_PNG, png));
        OMVFrame f;
        r.cam.readFrame(f); // the first raw frame sizes the stream (and is dropped)
        QVERIFY(r.cam.streamingResolution().width() > 0);
    }

    // A camera that stops answering mid-read: the read gives up with a timeout.
    void readsTimeOutWhenTheCameraGoesSilent()
    {
        {
            Rig r;
            r.cam.connect();
            r.dev.setFrame(FakeDevice::frame(4, 4, PIXFORMAT_GRAYSCALE, QByteArray(16, '\0')));
            r.dev.silenceOn = OMVPOpcode::CHANNEL_READ; // locked, then gone mid-read
            OMVFrame f;
            QVERIFY_THROWS_EXCEPTION(OMVPTimeoutException, r.cam.readFrame(f));
        }
        {
            Rig r;
            FakeDevice::Channel &p = r.dev.addChannel(4, "profile", FakeDevice::READ | FakeDevice::LOCK);
            p.data = QByteArray(48, '\0');
            p.shape = {1, 48};
            r.cam.connect();
            r.dev.silenceOn = OMVPOpcode::CHANNEL_UNLOCK; // read, then gone before the unlock
            QVERIFY_THROWS_EXCEPTION(OMVPTimeoutException, r.cam.readProfile());
        }
    }

    void profilerEdgeCases()
    {
        Rig r;
        FakeDevice::Channel &p = r.dev.addChannel(4, "profile", FakeDevice::READ | FakeDevice::LOCK);
        p.data = QByteArray(48, '\0');
        p.shape = {1, 48};
        r.cam.connect();

        // A lost read is retried (and the channel unlocked in between).
        r.dev.dropOpcode = OMVPOpcode::CHANNEL_READ;
        r.dev.dropOpcodeCount = 1;
        QCOMPARE(r.cam.readProfile().size(), 1);
        QVERIFY(!p.locked);
        // So is a lost unlock.
        r.dev.dropOpcode = OMVPOpcode::CHANNEL_UNLOCK;
        r.dev.dropOpcodeCount = 1;
        QCOMPARE(r.cam.readProfile().size(), 1);
        QVERIFY(!p.locked);

        // A bare reply to SHAPE: no shape.
        r.dev.replyWith[OMVPOpcode::CHANNEL_SHAPE] = QByteArray();
        QVERIFY(r.cam.readProfile().isEmpty());
        // A shape that isn't whole 32-bit values.
        r.dev.replyWith[OMVPOpcode::CHANNEL_SHAPE] = QByteArray(6, '\0');
        QVERIFY_THROWS_EXCEPTION(OMVPException, r.cam.readProfile());
        p.locked = false;

        // A shape whose size overflows 32 bits: only the records that are there.
        p.shape = {0x80000001u, 2};
        p.data = QByteArray(2, '\0');
        QCOMPARE(r.cam.readProfile().size(), 1);
    }

    // With events, the frame and script state come from events, re-polled after a second.
    void eventStateIsRepolledAfterASecond()
    {
        Rig r;
        r.cam.connect();
        QVERIFY(!r.cam.frameReady());
        QVERIFY(!r.cam.frameReady());
        QVERIFY(!r.cam.scriptRunning());
        QVERIFY(!r.cam.scriptRunning());
        QCOMPARE(r.cam.frameReadyAndScriptRunning(), qMakePair(false, false));
        QCOMPARE(r.cam.frameReadyAndScriptRunning(), qMakePair(false, false));
        QTest::qWait(1100);
        r.dev.running = true;
        QVERIFY(r.cam.scriptRunning());
        QVERIFY(!r.cam.frameReady());
        QCOMPARE(r.cam.frameReadyAndScriptRunning(), qMakePair(false, true));
    }

    // A bare ACK is an empty payload, not the bytes "true".
    void bareAcksAreEmpty()
    {
        Rig r;
        r.cam.connect();
        r.dev.channel(FakeDevice::STDOUT).data = "abc";
        r.dev.replyWith[OMVPOpcode::CHANNEL_READ] = QByteArray();
        QVERIFY(r.cam.channelRead(QStringLiteral("stdout"), 3).isEmpty());
    }

    // An open port isn't a connection, and a port that went away ends one cleanly.
    void connectionLifecycle()
    {
        Rig r;
        QVERIFY(!r.cam.isConnected()); // the port is open, but nothing is connected yet
        r.cam.connect();
        delete r.port;                 // unplugged
        QVERIFY(!r.cam.isConnected());
        r.cam.disconnect();
        QVERIFY_THROWS_EXCEPTION(OMVPTimeoutException, r.cam.connect());
    }

    void moreEvents()
    {
        Rig r;
        r.cam.connect();
        const int lists = r.dev.opcodes.count(OMVPOpcode::CHANNEL_LIST);
        r.port->inject(r.dev.emitEvent(0, OMVPEventType::CHANNEL_UNREGISTERED));
        r.port->inject(r.dev.emitEvent(FakeDevice::STDOUT, 0xFFFF)); // output waiting
        r.cam.pollEvents();
        r.cam.readDynamicChannels(); // the channel list is refreshed first
        QCOMPARE(r.dev.opcodes.count(OMVPOpcode::CHANNEL_LIST), lists + 1);
    }

    // A name that fills all 14 bytes has no terminator.
    void fullLengthChannelNames()
    {
        Rig r;
        r.cam.connect();
        r.dev.addChannel(5, "fourteen_chars", FakeDevice::READ | FakeDevice::DYNAMIC).data = "x";
        QByteArray list;
        for (const FakeDevice::Channel &c : std::as_const(r.dev.channels)) {
            list.append(char(c.id)).append(char(c.flags));
            QByteArray name = c.name.left(14);
            list.append(name).append(QByteArray(14 - name.size(), '\0'));
        }
        r.dev.replyWith[OMVPOpcode::CHANNEL_LIST] = list;
        r.cam.stop(); // refreshes the list
        QVERIFY(r.cam.hasChannel(QStringLiteral("fourteen_chars")));
    }

    void withoutCrcOrSequenceNumbers()
    {
        FakeDevice dev;
        FakePort *port = new FakePort(&dev);
        OMVCamera cam(port, false, false, false, true, 0.3, 3, 4096, 0.0);
        cam.connect();
        QVERIFY(!dev.crc);
        QVERIFY(!dev.seq);
        dev.channel(FakeDevice::STDOUT).data = "plain";
        QCOMPARE(cam.readStdout(), QStringLiteral("plain"));
        QVERIFY(!cam.frameReady(true)); // with events: the event state, no command
        cam.disconnect();
        delete port;
    }

    void stopWithoutAStdinChannel()
    {
        Rig r;
        r.cam.connect();
        r.dev.replyWith[OMVPOpcode::CHANNEL_LIST] = QByteArray();
        r.cam.stop();
        QCOMPARE(r.dev.stops, 0);
    }

    // Frame formats with and without raw streaming: only JPEG and PNG in raw mode resize the
    // stream and drop the frame; a raw-mode raw frame sizes the stream for its format.
    void frameFormatsAndRawMode()
    {
        Rig r;
        r.cam.connect();
        QImage img(8, 8, QImage::Format_RGB32);
        img.fill(Qt::green);
        QByteArray png;
        QBuffer buf(&png);
        buf.open(QIODevice::WriteOnly);
        img.save(&buf, "PNG");

        OMVFrame f;
        r.dev.setFrame(FakeDevice::frame(8, 8, PIXFORMAT_PNG, png));
        QVERIFY(r.cam.readFrame(f)); // not raw: a PNG frame is just a frame
        QCOMPARE(f.image.size(), QSize(8, 8));

        r.cam.streaming(true, true);
        r.dev.setFrame(FakeDevice::frame(4, 4, PIXFORMAT_GRAYSCALE, QByteArray(16, '\0')));
        QVERIFY(r.cam.readFrame(f)); // raw grayscale in raw mode: kept
        QVERIFY(r.cam.streamingResolution().width() > 0);
    }

    // The stream buffer size is the camera's say-so: none at all, or an absurd one, still
    // yields a sane stream size, quickly.
    void streamBufferSizesFromTheCamera()
    {
        for (uint32_t kb : {0u, 0xFFFFFFFFu}) {
            Rig r;
            r.dev.streamBufferKb = kb;
            r.cam.connect();
            r.cam.streaming(true, true);
            r.dev.setFrame(FakeDevice::frame(4, 4, PIXFORMAT_RGB565, QByteArray(32, '\0')));
            QElapsedTimer t;
            t.start();
            OMVFrame f;
            r.cam.readFrame(f);
            QVERIFY(t.elapsed() < 1000);
            QVERIFY(r.cam.streamingResolution().width() <= 65536);
            r.cam.printSystemInfo(); // a zero size isn't printed
        }
    }

    // A max payload below the protocol's minimum -- the camera's or ours -- is refused.
    void invalidMaxPayloads()
    {
        {
            Rig r;
            QByteArray caps(16, '\0');
            caps[0] = char(0x0F);
            caps[4] = char(8); // max payload 8
            r.dev.replyWith[OMVPOpcode::PROTO_GET_CAPS] = caps;
            QVERIFY_THROWS_EXCEPTION(OMVPException, r.cam.connect());
        }
        {
            Rig r(false, 20);
            QVERIFY_THROWS_EXCEPTION(OMVPException, r.cam.connect());
        }
    }

    void profilerModeInclusive()
    {
        Rig r;
        r.dev.addChannel(4, "profile", FakeDevice::READ | FakeDevice::LOCK);
        r.cam.connect();
        r.cam.profilerMode(false);
        QCOMPARE(r.lastIoctl(OMVPChannelIOCTL::PROFILE_MODE)->args, QList<uint32_t>({0}));
    }

    // Unsent bytes that drain while disconnecting; a port closed under a session.
    void disconnectEdges()
    {
        Rig r;
        r.cam.connect();
        r.port->drainAfter(1);
        r.cam.disconnect();
        r.cam.connect();
        r.port->close();
        QVERIFY(!r.cam.isConnected());
    }

    // With events, frameReady(true) reports the last frame event without asking.
    void frameReadyFromTheEvent()
    {
        Rig r;
        r.cam.connect();
        QVERIFY(!r.cam.frameReady(true));
        r.port->inject(r.dev.emitEvent(FakeDevice::STREAM_CH, 0xFFFF));
        r.cam.pollEvents();
        QVERIFY(r.cam.frameReady(true));
    }

    // Every pixel format, in raw mode and not; a JPEG in raw mode resizes the stream and is
    // dropped.
    void everyFormatInEveryMode()
    {
        Rig r;
        r.cam.connect();
        const QList<QPair<uint32_t, QByteArray>> raws = {
            {PIXFORMAT_BINARY, QByteArray(4 * 4, '\0')},
            {PIXFORMAT_GRAYSCALE, QByteArray(32 * 4, '\0')},
            {PIXFORMAT_RGB565, QByteArray(32 * 4 * 2, '\0')},
            {PIXFORMAT_ARGB8, QByteArray(32 * 4 * 4, '\0')},
        };
        for (bool raw : {false, true}) {
            r.cam.streaming(true, raw);
            for (const auto &fmt : raws) {
                r.dev.setFrame(FakeDevice::frame(32, 4, fmt.first, fmt.second));
                OMVFrame f;
                QVERIFY(r.cam.readFrame(f));
            }
        }
        const QSize before = r.cam.streamingResolution();
        r.dev.setFrame(FakeDevice::frame(16, 8, PIXFORMAT_JPEG, jpeg(16, 8)));
        OMVFrame f;
        QVERIFY(!r.cam.readFrame(f)); // raw mode, but a JPEG came: dropped...
        QVERIFY(r.cam.streamingResolution() != before); // ...and the stream resized for RGB565
    }

    // A camera that answers the sync and refuses everything else: the resync a failed command
    // starts fails at its capabilities step, which starts another resync, and so on. That
    // nesting is bounded -- the command fails -- where it used to run until the stack was gone.
    void aCameraThatOnlyAnswersTheSync()
    {
        Rig r;
        r.cam.connect();
        r.dev.nakNext = 100000;
        r.dev.nakStatus = OMVPStatus::INVALID;
        QVERIFY_THROWS_EXCEPTION(OMVPException, r.cam.memoryStats());
        QVERIFY(r.dev.opcodes.count(OMVPOpcode::PROTO_SYNC) < 20);

        // Once it behaves again, so does the session.
        r.dev.nakNext = 0;
        QCOMPARE(r.cam.memoryStats().size(), 2);
    }

    // One lost capabilities packet during a resync is still recovered from, by the nested resync.
    void aLostCapabilitiesPacketIsRetried()
    {
        Rig r;
        r.cam.connect();
        r.dev.dropResponses = 1;                    // the command's own response...
        r.dev.dropOpcode = OMVPOpcode::PROTO_GET_CAPS; // ...and then the resync's first GET_CAPS
        r.dev.dropOpcodeCount = 1;
        QCOMPARE(r.cam.memoryStats().size(), 2);
    }

    // A port that throws as the camera is destroyed: the destructor keeps it to itself.
    void destroyedOverAPortThatThrows()
    {
        FakeDevice dev;
        FakePort *port = new FakePort(&dev);
        {
            OMVCamera cam(port, true, true, false, true, 0.3, 3, 4096, 0.0);
            cam.connect();
            QVERIFY(cam.isConnected());
            port->throwOnFlush(true);
            QVERIFY_THROWS_EXCEPTION(std::runtime_error, cam.disconnect());
            QVERIFY(cam.isConnected()); // the disconnect didn't get to finish
        }
        delete port;
    }
};

QTEST_GUILESS_MAIN(TestCamera)
#include "tst_camera.moc"
