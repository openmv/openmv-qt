/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2025-2026 OpenMV, LLC.
 *
 * The session layer end to end: OMVSession and OMVSerialThread, with their real thread and
 * queue, against a simulated camera on a local TCP port -- a v2 camera (FakeDevice) and a v1
 * camera (FakeV1Device). These pin down what the session does today, command by command, so
 * that restructuring it can be checked.
 */

#include "fakedevice.h"
#include "fakeserver.h"
#include "fakev1bootloader.h"
#include "fakev1device.h"
#include "omv_constants.h"
#include "omv_debug.h"
#include "omv_image.h"
#include "omv_session.h"
#include "testlog.h"

#include <QtCore/QBuffer>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtGui/QImage>
#include <QtGui/QPixmap>
#include <QtTest/QSignalSpy>
#include <QtTest/QtTest>

using namespace omv;
using namespace omv::session;

namespace {

// Short timeouts, so the failure paths don't take the seconds they take on a real link.
QJsonDocument settings(int v1ReadTimeoutMs = 400, double v2TimeoutSec = 0.4)
{
    QJsonObject v1;
    v1[QStringLiteral("overrideReadTimeout")] = v1ReadTimeoutMs;
    v1[QStringLiteral("overrideReadStallTimeout")] = v1ReadTimeoutMs / 2;
    v1[QStringLiteral("overrideFlushTimeout")] = 20;
    v1[QStringLiteral("overrideFlushMaxTimeout")] = 200;
    QJsonObject v2;
    v2[QStringLiteral("overrideTimeout")] = v2TimeoutSec;
    QJsonObject protocol;
    protocol[QStringLiteral("v1")] = v1;
    protocol[QStringLiteral("v2")] = v2;
    // The board table: what the fake v2 camera's USB IDs (37C5:1206) are called.
    QJsonObject board;
    board[QStringLiteral("boardVidPid")] = QStringLiteral("37C5:1206");
    board[QStringLiteral("boardPidMask")] = QStringLiteral("FFFF");
    board[QStringLiteral("boardArchString")] = QStringLiteral("OPENMV N6");
    board[QStringLiteral("boardType")] = QStringLiteral("N6");
    QJsonObject root;
    root[QStringLiteral("protocol")] = protocol;
    root[QStringLiteral("boards")] = QJsonArray({board});
    return QJsonDocument(root);
}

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

// A session and the simulated camera it talks to.
template <typename Device>
struct Rig
{
    Device dev;
    FakeServer server;
    OMVSerialThread *thread;
    OMVSession *io;

    explicit Rig(const QJsonDocument &s = settings())
        : server([this](const QByteArray &bytes) { return dev.feed(bytes); }),
          thread(new OMVSerialThread(s)),
          io(new OMVSession(thread)) {}

    ~Rig()
    {
        delete io;
        delete thread;   // its worker and thread delete themselves, then the socket closes
        QTest::qWait(30);
    }

    // Change the camera from the test: on the server's thread, where the camera lives.
    void camera(const std::function<void(Device &)> &f)
    {
        server.run([this, &f] { f(dev); });
    }

    bool open()
    {
        QSignalSpy opened(thread, &OMVSerialThread::openResult);
        emit thread->open(server.portName());
        return opened.wait(3000) && opened.at(0).at(0).toString().isEmpty();
    }

    // Open and detect the protocol, as the IDE does on connect.
    bool connect(bool split = false)
    {
        if (!open()) {
            return false;
        }
        QSignalSpy detected(io, &OMVSession::protocolVersionDone);
        io->checkProtocolVerison(split);
        return detected.wait(3000);
    }
};

using V1 = Rig<FakeV1Device>;
using V2 = Rig<FakeDevice>;
using Bootloader = Rig<FakeV1Bootloader>;

} // namespace

// The commands the data-driven tests below run in each state.
using Command = std::function<void(OMVSession *)>;

void commandRows()
{
    QTest::addColumn<Command>("command");
    auto row = [](const char *name, Command c) { QTest::newRow(name) << c; };
    row("getFirmwareVersion", [](OMVSession *io) { io->getFirmwareVersion(); });
    row("getArchString", [](OMVSession *io) { io->getArchString(); });
    row("getJPEGPreferred", [](OMVSession *io) { io->getJPEGPreferred(); });
    row("getSystemInfo", [](OMVSession *io) { io->getSystemInfo(); });
    row("getMemoryStats", [](OMVSession *io) { io->getMemoryStats(); });
    row("getProtocolStats", [](OMVSession *io) { io->getProtocolStats(); });
    row("readChannels", [](OMVSession *io) { io->readChannels(); });
    row("writeChannel", [](OMVSession *io) { io->writeChannel(QStringLiteral("data"), "abc"); });
    row("frameSizeDump", [](OMVSession *io) { io->frameSizeDump(); });
    row("scriptExec", [](OMVSession *io) { io->scriptExec("print(1)\n"); });
    row("scriptStop", [](OMVSession *io) { io->scriptStop(); });
    row("getScriptRunning", [](OMVSession *io) { io->getScriptRunning(); });
    row("templateSave", [](OMVSession *io) { io->templateSave(1, 2, 3, 4, "/t.pgm"); });
    row("descriptorSave", [](OMVSession *io) { io->descriptorSave(1, 2, 3, 4, "/d.orb"); });
    row("getAttribute", [](OMVSession *io) { io->getAttribute(ATTR_BRIGHTNESS); });
    row("setAttribute", [](OMVSession *io) { io->setAttribute(ATTR_BRIGHTNESS, 2); });
    row("sysReset", [](OMVSession *io) { io->sysReset(false); });
    row("sysResetToBootloader", [](OMVSession *io) { io->sysReset(true); });
    row("setStreamSource", [](OMVSession *io) { io->setStreamSource(0x7725); });
    row("fbEnable", [](OMVSession *io) { io->fbEnable(true); });
    row("fbDisable", [](OMVSession *io) { io->fbEnable(false); });
    row("jpegEnable", [](OMVSession *io) { io->jpegEnable(true); });
    row("getTxBuffer", [](OMVSession *io) { io->getTxBuffer(); });
    row("sensorId", [](OMVSession *io) { io->sensorId(); });
    row("mainTerminalInput", [](OMVSession *io) { io->mainTerminalInputEnable(true); io->mainTerminalInput("ls\r"); });
    row("timeInput", [](OMVSession *io) { io->timeInput(); });
    row("getState", [](OMVSession *io) { io->getState(); });
    row("readProfile", [](OMVSession *io) { io->readProfile(); });
    row("setProfileMode", [](OMVSession *io) { io->setProfileMode(1); });
    row("setEventCounter", [](OMVSession *io) { io->setEventCounter(0, 0x11); });
    row("profileReset", [](OMVSession *io) { io->profileReset(); });
}

// Issue the command and wait until everything it queued has completed.
// The v1 serial bootloader's commands.
void bootloaderRows()
{
    QTest::addColumn<Command>("command");
    auto row = [](const char *name, Command c) { QTest::newRow(name) << c; };
    row("bootloaderStart", [](OMVSession *io) { io->bootloaderStart(); });
    row("bootloaderReset", [](OMVSession *io) { io->bootloaderReset(); });
    row("bootloaderQuery", [](OMVSession *io) { io->bootloaderQuery(); });
    row("flashErase", [](OMVSession *io) { io->flashErase(4); });
    row("flashWrite", [](OMVSession *io) { io->flashWrite(QByteArray(56, 'f')); });
    row("bootloaderQSPIFErase", [](OMVSession *io) { io->bootloaderQSPIFErase(2); });
    row("bootloaderQSPIFWrite", [](OMVSession *io) { io->bootloaderQSPIFWrite(QByteArray(56, 'q')); });
    row("bootloaderQSPIFLayout", [](OMVSession *io) { io->bootloaderQSPIFLayout(); });
    row("bootloaderQSPIFMemtest", [](OMVSession *io) { io->bootloaderQSPIFMemtest(); });
}

bool run(OMVSession *io, const Command &command)
{
    QSignalSpy emptied(io, &OMVSession::queueEmpty);
    command(io);
    if (io->queueisEmpty()) {
        return true; // nothing to wait for: the command does nothing on this protocol
    }
    return emptied.wait(8000) || io->queueisEmpty();
}

Q_DECLARE_METATYPE(Command)

class TestSession : public QObject
{
    Q_OBJECT

private slots:
    void init() { enableTestLogging(); }

    // ---- protocol detection --------------------------------------------------------------

    void detectsV1()
    {
        V1 r;
        QVERIFY(r.connect());
        QVERIFY(!r.io->v2ProtocolEnabled());
    }

    void detectsV2()
    {
        V2 r;
        QVERIFY(r.connect());
        QVERIFY(r.io->v2ProtocolEnabled());
    }

    // The probe sent in six-byte parts (for cameras that can't take it in one).
    void detectsEitherWithASplitProbe()
    {
        {
            V1 r;
            QVERIFY(r.connect(true));
            QVERIFY(!r.io->v2ProtocolEnabled());
        }
        {
            V2 r;
            QVERIFY(r.connect(true));
            QVERIFY(r.io->v2ProtocolEnabled());
        }
    }

    // A network link is known to be v2: no probe.
    void forcedV2()
    {
        V2 r;
        QVERIFY(r.open());
        QSignalSpy done(r.io, &OMVSession::protocolVersionDone);
        r.io->forceV2Protocol();
        QVERIFY(done.wait(3000));
        QVERIFY(r.io->v2ProtocolEnabled());
        QVERIFY(r.dev.opcodes.isEmpty()); // nothing was sent to find out
    }

    void openFailsOnABadPort()
    {
        V2 r;
        QSignalSpy opened(r.thread, &OMVSerialThread::openResult);
        emit r.thread->open(QStringLiteral("nothing:256.0.0.1:1"));
        QVERIFY(opened.wait(5000));
        QVERIFY(!opened.at(0).at(0).toString().isEmpty());
    }

    // ---- the same commands over each protocol --------------------------------------------

    void firmwareVersion_data()
    {
        QTest::addColumn<bool>("v2");
        QTest::newRow("v1") << false;
        QTest::newRow("v2") << true;
    }

    void firmwareVersion()
    {
        QFETCH(bool, v2);
        if (v2) {
            V2 r;
            QVERIFY(r.connect());
            QSignalSpy got(r.io, &OMVSession::firmwareVersion);
            r.io->getFirmwareVersion();
            QVERIFY(got.wait(3000));
            QCOMPARE(got.at(0), QVariantList({6, 0, 0}));
        } else {
            V1 r;
            QVERIFY(r.connect());
            QSignalSpy got(r.io, &OMVSession::firmwareVersion);
            r.io->getFirmwareVersion();
            QVERIFY(got.wait(3000));
            QCOMPARE(got.at(0), QVariantList({4, 5, 9}));
        }
    }

    void v1ArchString()
    {
        V1 r;
        QVERIFY(r.connect());
        QSignalSpy got(r.io, &OMVSession::archString);
        r.io->getArchString();
        QVERIFY(got.wait(3000));
        QCOMPARE(got.at(0).at(0).toString(), QString::fromLatin1(r.dev.archString));
    }

    void v2ArchString()
    {
        V2 r;
        QVERIFY(r.connect());
        QSignalSpy version(r.io, &OMVSession::firmwareVersion);
        r.io->getFirmwareVersion(); // connects the camera
        QVERIFY(version.wait(3000));
        QSignalSpy got(r.io, &OMVSession::archString);
        r.io->getArchString();
        QVERIFY(got.wait(3000));
        // The board's name from the settings' board table, and the camera's device ID.
        QCOMPARE(got.at(0).at(0).toString(), QStringLiteral("OPENMV N6 [N6:111111112222222233333333]"));
    }

    void v1RunsAndStopsAScript()
    {
        V1 r;
        QVERIFY(r.connect());

        QSignalSpy started(r.io, &OMVSession::scriptExecDone);
        r.io->scriptExec("print('hi')\n");
        QVERIFY(started.wait(3000));
        QCOMPARE(r.dev.scripts, QList<QByteArray>({"print('hi')\n"}));

        QSignalSpy running(r.io, &OMVSession::scriptRunning);
        r.io->getScriptRunning();
        QVERIFY(running.wait(3000));
        QCOMPARE(running.at(0).at(0).toBool(), true);

        QSignalSpy stopped(r.io, &OMVSession::scriptStopDone);
        r.io->scriptStop();
        QVERIFY(stopped.wait(3000));
        QCOMPARE(r.dev.stops, 1);

        r.io->getScriptRunning();
        QVERIFY(running.wait(3000));
        QCOMPARE(running.at(1).at(0).toBool(), false);
    }

    // A script whose length is a multiple of 64 gets a newline added: a write that size would
    // be followed by a zero-length USB packet, which the camera must never see.
    void v1PadsScriptsOffThePacketSize()
    {
        V1 r;
        QVERIFY(r.connect());
        QSignalSpy started(r.io, &OMVSession::scriptExecDone);
        r.io->scriptExec(QByteArray(128, '#'));
        QVERIFY(started.wait(3000));
        QCOMPARE(r.dev.scripts.at(0).size(), 129);
        QVERIFY(r.dev.scripts.at(0).endsWith('\n'));
    }

    void v2RunsAndStopsAScript()
    {
        V2 r;
        QVERIFY(r.connect());
        QSignalSpy version(r.io, &OMVSession::firmwareVersion);
        r.io->getFirmwareVersion();
        QVERIFY(version.wait(3000));

        QSignalSpy started(r.io, &OMVSession::scriptExecDone);
        r.io->scriptExec("print('hi')\n");
        QVERIFY(started.wait(3000));
        QCOMPARE(r.dev.executed, QStringList({QStringLiteral("print('hi')\n")}));

        QSignalSpy stopped(r.io, &OMVSession::scriptStopDone);
        r.io->scriptStop();
        QVERIFY(stopped.wait(3000));
        QCOMPARE(r.dev.stops, 1);
    }

    void v1ReadsPrintOutput()
    {
        V1 r;
        QVERIFY(r.connect());
        r.camera([](FakeV1Device &d) { d.text = "one\ntwo\npart"; });

        QSignalSpy printed(r.io, &OMVSession::printData);
        QSignalSpy empty(r.io, &OMVSession::printEmpty);
        r.io->getTxBuffer();
        QVERIFY(empty.wait(3000));
        // Whole lines come out; the unfinished one waits for its newline.
        QCOMPARE(printed.at(0).at(0).toByteArray(), QByteArray("one\ntwo\n"));
        QCOMPARE(empty.at(0).at(0).toBool(), false);

        r.camera([](FakeV1Device &d) { d.text = "ial\n"; });
        r.io->getTxBuffer();
        QVERIFY(empty.wait(3000));
        QCOMPARE(printed.at(1).at(0).toByteArray(), QByteArray("partial\n"));
        QCOMPARE(empty.at(1).at(0).toBool(), true);

        // Nothing waiting.
        r.io->getTxBuffer();
        QVERIFY(empty.wait(3000));
        QCOMPARE(printed.size(), 2);
    }

    void v1ReadsAFrame()
    {
        V1 r;
        QVERIFY(r.connect());
        const QByteArray pixels(8 * 4, '\x40');
        r.camera([&](FakeV1Device &d) { d.setFrame(8, 4, 1, pixels); }); // bpp 1: grayscale

        QSignalSpy frame(r.io, &OMVSession::frameBufferData);
        QSignalSpy empty(r.io, &OMVSession::frameBufferEmpty);
        r.io->frameSizeDump();
        QVERIFY(empty.wait(3000));
        QCOMPARE(frame.size(), 1);
        QCOMPARE(frame.at(0).at(0).value<QPixmap>().size(), QSize(8, 4));
        QCOMPARE(empty.at(0).at(0).toBool(), false);

        // No frame waiting.
        r.io->frameSizeDump();
        QVERIFY(empty.wait(3000));
        QCOMPARE(frame.size(), 1);
        QCOMPARE(empty.at(1).at(0).toBool(), true);
    }

    void v2ReadsAFrame()
    {
        V2 r;
        QVERIFY(r.connect());
        QSignalSpy version(r.io, &OMVSession::firmwareVersion);
        r.io->getFirmwareVersion();
        QVERIFY(version.wait(3000));
        QSignalSpy frame(r.io, &OMVSession::frameBufferData);
        QSignalSpy empty(r.io, &OMVSession::frameBufferEmpty);

        // Nothing announced: no frame is read.
        r.io->frameSizeDump();
        QVERIFY(empty.wait(3000));
        QCOMPARE(empty.at(0).at(0).toBool(), true);

        // The camera announces a frame with an event; then it is read.
        QByteArray event;
        r.camera([&event](FakeDevice &d) {
            d.setFrame(FakeDevice::frame(16, 8, omv::PIXFORMAT_JPEG, jpeg(16, 8)));
            event = d.emitEvent(FakeDevice::STREAM_CH, 0xFFFF);
        });
        r.server.send(event);
        QTest::qWait(50); // the serial thread polls for events when idle
        r.io->frameSizeDump();
        QVERIFY(frame.wait(3000));
        QCOMPARE(frame.at(0).at(0).value<QPixmap>().size(), QSize(16, 8));
    }

    void v1SensorIdAndAttributes()
    {
        V1 r;
        QVERIFY(r.connect());

        QSignalSpy id(r.io, &OMVSession::sensorIdDone);
        r.io->sensorId();
        QVERIFY(id.wait(3000));

        QSignalSpy set(r.io, &OMVSession::setAttrributeDone);
        r.io->setAttribute(ATTR_CONTRAST, 3);
        QVERIFY(set.wait(3000));
        QCOMPARE(r.dev.attributes.value(ATTR_CONTRAST), uint8_t(3));

        QSignalSpy got(r.io, &OMVSession::attribute);
        r.io->getAttribute(ATTR_CONTRAST);
        QVERIFY(got.wait(3000));
        QCOMPARE(got.at(0).at(0).toInt(), 3);
    }

    void v1EnablesTheFrameBufferAndResets()
    {
        V1 r;
        QVERIFY(r.connect());

        QSignalSpy enabled(r.io, &OMVSession::fbEnableDone);
        r.io->fbEnable(true);
        QVERIFY(enabled.wait(3000));
        QVERIFY(r.dev.frameBufferEnabled);

        QSignalSpy reset(r.io, &OMVSession::sysResetDone);
        r.io->sysReset();
        QVERIFY(reset.wait(3000));
        QVERIFY(r.dev.resetRequested);
        QVERIFY(!r.dev.resetToBootloader);
    }

    // ---- failure and close -----------------------------------------------------------------

    // A v1 camera that stops answering. A command marked abort-okay (the firmware version is one)
    // gives up after the read-stall timeout and reports what it got -- nothing, so zeros -- as a
    // result. Any other command fails: it reports its failure value and sets the timeout flag.
    void v1TimesOut()
    {
        V1 r;
        QVERIFY(r.connect());
        r.camera([](FakeV1Device &d) { d.silent = true; });

        QSignalSpy version(r.io, &OMVSession::firmwareVersion);
        r.io->getFirmwareVersion();
        QVERIFY(version.wait(5000));
        QCOMPARE(version.at(0), QVariantList({0, 0, 0}));
        QVERIFY(!r.io->getTimeout());

        QSignalSpy running(r.io, &OMVSession::scriptRunning);
        r.io->getScriptRunning();
        QVERIFY(running.wait(5000));
        QCOMPARE(running.at(0).at(0).toBool(), false);
        QVERIFY(r.io->getTimeout());
        QVERIFY(!r.io->getTimeout()); // reading it clears it
        QVERIFY(r.io->queueisEmpty());
    }

    void closes_data()
    {
        QTest::addColumn<bool>("v2");
        QTest::newRow("v1") << false;
        QTest::newRow("v2") << true;
    }

    void closes()
    {
        QFETCH(bool, v2);
        if (v2) {
            V2 r;
            QVERIFY(r.connect());
            QSignalSpy closed(r.io, &OMVSession::closeResponse);
            r.io->close();
            QVERIFY(closed.wait(3000));
            QVERIFY(!r.io->v2ProtocolEnabled());
        } else {
            V1 r;
            QVERIFY(r.connect());
            QSignalSpy closed(r.io, &OMVSession::closeResponse);
            r.io->close();
            QVERIFY(closed.wait(3000));
        }
    }

    // ---- the v1 transport (OMVSerialThreadWorker::command) ---------------------------------

    // The largest read the link carries in one go is found by trying sizes from 4096 down,
    // halving until one comes back whole. (No firmware implements LEARN_MTU, and the IDE only
    // asks firmware 9.9.9 or later, so in the field the MTU stays at its 1 GB default.)
    void v1LearnsTheMtu()
    {
        V1 r;
        QVERIFY(r.connect());
        r.camera([](FakeV1Device &d) { d.maxLearnMtu = 600; }); // 4095, 2047 and 1023 fail; 511 works

        QSignalSpy learned(r.io, &OMVSession::learnedMTU);
        r.io->learnMTU();
        QVERIFY(learned.wait(5000));
        QCOMPARE(learned.at(0).at(0).toBool(), true);
        QCOMPARE(r.dev.opcodes.count(uint8_t(0x84)), 4);

        // A 2000-byte frame is now read in four pieces (3 x 511 and the rest) and put together.
        const QByteArray pixels(50 * 40, '\x40');
        r.camera([&](FakeV1Device &d) { d.opcodes.clear(); d.setFrame(50, 40, 1, pixels); });
        QSignalSpy frame(r.io, &OMVSession::frameBufferData);
        QSignalSpy empty(r.io, &OMVSession::frameBufferEmpty);
        r.io->frameSizeDump();
        QVERIFY(frame.wait(5000));
        QCOMPARE(frame.at(0).at(0).value<QPixmap>().size(), QSize(50, 40));
        QCOMPARE(r.dev.opcodes.count(uint8_t(0x82)), 4);
        QCOMPARE(empty.size(), 1); // one frame, reported once
        QCOMPARE(empty.at(0).at(0).toBool(), false);

        // If a piece comes back short, the frame is dropped once the last piece is in.
        r.camera([&](FakeV1Device &d) { d.setFrame(50, 40, 1, pixels); d.shortReplies = 100; });
        r.io->frameSizeDump();
        QTRY_COMPARE_WITH_TIMEOUT(empty.size(), 2, 8000);
        QCOMPARE(frame.size(), 1);
    }

    void v1FailsToLearnTheMtu()
    {
        V1 r;
        QVERIFY(r.connect());
        r.camera([](FakeV1Device &d) { d.maxLearnMtu = 0; }); // nothing ever comes back

        QSignalSpy learned(r.io, &OMVSession::learnedMTU);
        r.io->learnMTU();
        QVERIFY(learned.wait(5000));
        QCOMPARE(learned.at(0).at(0).toBool(), false);
        QVERIFY(r.io->getTimeout());

        // The port was dropped: the next command fails without a camera, and so does learning.
        QSignalSpy running(r.io, &OMVSession::scriptRunning);
        r.io->getScriptRunning();
        QVERIFY(running.wait(3000));
        QVERIFY(r.io->getTimeout());
        r.io->learnMTU();
        QVERIFY(learned.wait(3000));
        QCOMPARE(learned.at(1).at(0).toBool(), false);
    }

    // A v2 camera that is already talking (a running script's events) is recognized from what
    // arrives while the probe drains the port: nothing is written to find out.
    void probeRecognizesAV2CameraByItsTraffic_data()
    {
        QTest::addColumn<bool>("split");
        QTest::newRow("whole") << false;
        QTest::newRow("split") << true;
    }

    void probeRecognizesAV2CameraByItsTraffic()
    {
        QFETCH(bool, split);
        V2 r;
        QVERIFY(r.open());
        QByteArray event;
        r.camera([&event](FakeDevice &d) { event = d.emitEvent(FakeDevice::STDOUT, 0xFFFF); });
        r.server.send("some REPL text\r\n" + event);
        QTest::qWait(50);

        QSignalSpy detected(r.io, &OMVSession::protocolVersionDone);
        r.io->checkProtocolVerison(split);
        QVERIFY(detected.wait(3000));
        QVERIFY(r.io->v2ProtocolEnabled());
        QVERIFY(r.dev.opcodes.isEmpty()); // the probe was never written
    }

    // The v1 debug log: off, commands (1), plus the chunk reads that make up frames and print
    // output (2), plus a hex preview of each payload (3).
    void v1DebugLog()
    {
        QStringList lines;
        enableTestLogging(true);
        OMVDebug::setSink([&lines](const QString &l) { lines.append(l); });

        V1 r;
        QVERIFY(r.connect());
        auto readFrame = [&] {
            r.camera([](FakeV1Device &d) { d.setFrame(8, 4, 1, QByteArray(32, '\x40')); });
            QSignalSpy empty(r.io, &OMVSession::frameBufferEmpty);
            r.io->frameSizeDump();
            QVERIFY(empty.wait(3000));
        };

        OMVSerialThread::setDebugLevel(1);
        lines.clear();
        readFrame();
        QString log = lines.join(QString());
        QVERIFY(log.contains(QStringLiteral("FRAME_SIZE")));
        QVERIFY(!log.contains(QStringLiteral("FRAME_DUMP"))); // a chunk read: level 2
        QVERIFY(!log.contains(QStringLiteral("bytes=")));

        OMVSerialThread::setDebugLevel(2);
        lines.clear();
        readFrame();
        log = lines.join(QString());
        QVERIFY(log.contains(QStringLiteral("FRAME_DUMP")));
        QVERIFY(!log.contains(QStringLiteral("bytes=")));

        OMVSerialThread::setDebugLevel(3);
        lines.clear();
        readFrame();
        QSignalSpy started(r.io, &OMVSession::scriptExecDone);
        r.io->scriptExec("x=1\n"); // its payload is a write with no opcode of its own
        QVERIFY(started.wait(3000));
        log = lines.join(QString());
        QVERIFY(log.contains(QStringLiteral("bytes=30 82"))); // the FRAME_DUMP command's bytes
        QVERIFY(log.contains(QStringLiteral("bytes=78 3d 31 0a"))); // the script

        // A failed read is logged too; so is one cut short by a stall.
        r.camera([](FakeV1Device &d) { d.silent = true; });
        lines.clear();
        QSignalSpy running(r.io, &OMVSession::scriptRunning);
        r.io->getScriptRunning();
        QVERIFY(running.wait(5000));
        QVERIFY(lines.join(QString()).contains(QStringLiteral("FAIL")));

        OMVSerialThread::setDebugLevel(0);
    }

    void v1StalledReadsAreLogged()
    {
        QStringList lines;
        enableTestLogging(true);
        OMVDebug::setSink([&lines](const QString &l) { lines.append(l); });
        OMVSerialThread::setDebugLevel(1);

        V1 r;
        QVERIFY(r.connect());
        r.camera([](FakeV1Device &d) { d.silent = true; });
        QSignalSpy version(r.io, &OMVSession::firmwareVersion);
        r.io->getFirmwareVersion(); // abort-okay: gives up on the stall, as a result
        QVERIFY(version.wait(5000));
        QVERIFY(lines.join(QString()).contains(QStringLiteral("[stall]")));
        OMVSerialThread::setDebugLevel(0);
    }

    // A reply that comes back short is a timeout, like none at all.
    void v1ShortRepliesTimeOut()
    {
        V1 r;
        QVERIFY(r.connect());
        r.camera([](FakeV1Device &d) { d.shortReplies = 1; });
        QSignalSpy running(r.io, &OMVSession::scriptRunning);
        r.io->getScriptRunning();
        QVERIFY(running.wait(5000));
        QVERIFY(r.io->getTimeout());
    }

    // Every v1 command is followed by a short wait (1 ms; 2 on macOS), so as not to overload the
    // camera -- with no setting at all.
    void v1PerCommandWaitByDefault()
    {
        V1 r{QJsonDocument()};
        QVERIFY(r.connect());
        QElapsedTimer t;
        t.start();
        QSignalSpy running(r.io, &OMVSession::scriptRunning);
        for (int i = 0; i < 50; ++i) {
            r.io->getScriptRunning();
        }
        QTRY_COMPARE_WITH_TIMEOUT(running.size(), 50, 10000);
        QVERIFY(t.elapsed() >= 50); // fifty commands, at least 1 ms after each
    }

    // The settings can make every command wait a moment after it, for cameras that need it.
    void v1PerCommandWait()
    {
        QJsonDocument doc = settings();
        QJsonObject root = doc.object();
        QJsonObject protocol = root.value(QStringLiteral("protocol")).toObject();
        QJsonObject v1 = protocol.value(QStringLiteral("v1")).toObject();
        v1[QStringLiteral("overridePerCommandWait")] = 20;
        v1[QStringLiteral("overrideWriteTimeout")] = 1000;
        protocol[QStringLiteral("v1")] = v1;
        root[QStringLiteral("protocol")] = protocol;

        V1 r{QJsonDocument(root)};
        QVERIFY(r.connect());
        QElapsedTimer t;
        t.start();
        QSignalSpy running(r.io, &OMVSession::scriptRunning);
        for (int i = 0; i < 5; ++i) {
            r.io->getScriptRunning();
        }
        QTRY_COMPARE_WITH_TIMEOUT(running.size(), 5, 5000);
        QVERIFY(t.elapsed() >= 100); // five commands, 20 ms after each
    }

    // ---- opening and closing -----------------------------------------------------------------

    // Opening again replaces the port (and, for v2, the camera on it).
    void reopens()
    {
        V2 r;
        QVERIFY(r.connect());
        QSignalSpy version(r.io, &OMVSession::firmwareVersion);
        r.io->getFirmwareVersion();
        QVERIFY(version.wait(3000));

        QVERIFY(r.open());
        r.io->getFirmwareVersion();
        QVERIFY(version.wait(3000));
        QCOMPARE(version.at(1), QVariantList({6, 0, 0}));
    }

    // Closing a connected v2 camera disconnects it, and v2 mode ends.
    void v2ClosesAConnectedCamera()
    {
        V2 r;
        QVERIFY(r.connect());
        QSignalSpy version(r.io, &OMVSession::firmwareVersion);
        r.io->getFirmwareVersion();
        QVERIFY(version.wait(3000));

        QSignalSpy closed(r.io, &OMVSession::closeResponse);
        r.io->close();
        QVERIFY(closed.wait(3000));
        QVERIFY(!r.io->v2ProtocolEnabled());
        QVERIFY(!r.io->getTimeout());

        // With the port closed, v2 commands report a timeout.
        r.io->forceV2Protocol();
        r.io->getFirmwareVersion();
        QVERIFY(version.wait(3000));
        QCOMPARE(version.at(1), QVariantList({0, 0, 0}));
        QVERIFY(r.io->getTimeout());
    }

    // ---- the v1 serial bootloader ----------------------------------------------------------

    // Starting the bootloader resets the camera into it (over whichever protocol it speaks),
    // drops the port, and then looks for the bootloader's serial port until it answers or the
    // search is stopped. There is no bootloader here, so: reset, search, stop.
    void bootloaderStartResetsTheCameraAndSearches_data()
    {
        QTest::addColumn<bool>("v2");
        QTest::newRow("v1") << false;
        QTest::newRow("v2") << true;
    }

    void bootloaderStartResetsTheCameraAndSearches()
    {
        QFETCH(bool, v2);
        V1 v1Rig;
        V2 v2Rig;
        OMVSerialThread *thread = v2 ? v2Rig.thread : v1Rig.thread;
        QVERIFY(v2 ? v2Rig.connect() : v1Rig.connect());

        QSignalSpy started(thread, &OMVSerialThread::bootloaderStartResponse);
        emit thread->bootloaderStart(QString());
        if (v2) {
            QTRY_VERIFY_WITH_TIMEOUT(v2Rig.dev.bootRequested, 5000);
        } else {
            QTRY_VERIFY_WITH_TIMEOUT(v1Rig.dev.resetRequested, 5000);
            QVERIFY(!v1Rig.dev.resetToBootloader); // a plain reset: the bootloader runs first on boot
        }
        QTest::qWait(100);
        QCOMPARE(started.size(), 0); // still searching

        QSignalSpy stopped(thread, &OMVSerialThread::bootloaderStopResponse);
        emit thread->bootloaderStop();
        QVERIFY(started.wait(5000));
        QCOMPARE(started.at(0).at(0).toBool(), false);
        QCOMPARE(stopped.size(), 1);

        QSignalSpy reset(thread, &OMVSerialThread::bootloaderResetResponse);
        emit thread->bootloaderReset();
        QVERIFY(reset.wait(3000));
    }

    // With no port open there is nothing to reset: straight to the search.
    void bootloaderStartWithoutAPort()
    {
        V1 r;
        QSignalSpy started(r.thread, &OMVSerialThread::bootloaderStartResponse);
        emit r.thread->bootloaderStart(QStringLiteral("COM99"));
        QTest::qWait(50);
        emit r.thread->bootloaderStop();
        QVERIFY(started.wait(5000));
        QCOMPARE(started.at(0).at(0).toBool(), false);
        QVERIFY(r.dev.opcodes.isEmpty());
    }

    // ---- settings ------------------------------------------------------------------------------

    // Every v2 setting can be overridden from the settings document.
    void v2SettingsOverrides()
    {
        QJsonObject v2;
        v2[QStringLiteral("overrideCRC")] = 0;
        v2[QStringLiteral("overrideSEQ")] = 0;
        v2[QStringLiteral("overrideACK")] = 1;
        v2[QStringLiteral("overrideEvents")] = 0;
        v2[QStringLiteral("overrideTimeout")] = 0.5;
        v2[QStringLiteral("overrideMaxRetry")] = 2;
        v2[QStringLiteral("overrideMaxPayload")] = 1024;
        v2[QStringLiteral("overrideDropRate")] = 0.0;
        QJsonObject protocol;
        protocol[QStringLiteral("v2")] = v2;
        QJsonObject root;
        root[QStringLiteral("protocol")] = protocol;

        V2 r{QJsonDocument(root)};
        QVERIFY(r.connect());
        QSignalSpy version(r.io, &OMVSession::firmwareVersion);
        r.io->getFirmwareVersion();
        QVERIFY(version.wait(3000));
        QCOMPARE(version.at(0), QVariantList({6, 0, 0}));
        QVERIFY(!r.dev.crc);
        QVERIFY(!r.dev.seq);
        QVERIFY(r.dev.ack);
        QVERIFY(!r.dev.events);
        QCOMPARE(r.dev.maxPayload, uint16_t(1024));
    }

    // ---- every command, in every state -----------------------------------------------------

    void v1Commands_data() { commandRows(); }

    // On a working v1 camera every command completes without a timeout.
    void v1Commands()
    {
        QFETCH(Command, command);
        V1 r;
        QVERIFY(r.connect());
        r.camera([](FakeV1Device &d) {
            d.text = "hello\n";
            d.setFrame(8, 4, 1, QByteArray(32, '\x40'));
        });
        QVERIFY(run(r.io, command));
        QVERIFY(!r.io->getTimeout());
        QVERIFY(r.io->queueisEmpty());
    }

    void v1CommandsWithTheOlderForms_data() { commandRows(); }

    // Newer firmware takes some commands' arguments as a payload instead of inline, and reports
    // state in one variable-size read; the IDE switches these on by firmware version.
    void v1CommandsWithTheOlderForms()
    {
        QFETCH(Command, command);
        V1 r;
        QVERIFY(r.connect());
        r.io->breakUpGetAttributeCommand(true);
        r.io->breakUpSetAttributeCommand(true);
        r.io->breakUpFBEnable(true);
        r.io->breakUpJPEGEnable(true);
        r.io->newPixformatEnable(true);
        r.io->rgb565ByteReservedEnable(true);
        r.io->setGetStateVariableSize(true);
        r.camera([](FakeV1Device &d) {
            d.getStateLen = 63;
            d.text = "hello\n";
        });
        QVERIFY(run(r.io, command));
        QVERIFY(!r.io->getTimeout());
        QVERIFY(r.io->queueisEmpty());
    }

    void v1CommandsOnASilentCamera_data() { commandRows(); }

    // A v1 camera that has stopped answering: every command still completes -- the queue never
    // sticks -- and the ones that read something raise the timeout flag, unless they are
    // abort-okay reads, which give up quietly.
    void v1CommandsOnASilentCamera()
    {
        QFETCH(Command, command);
        V1 r;
        QVERIFY(r.connect());
        r.camera([](FakeV1Device &d) { d.silent = true; });
        QVERIFY(run(r.io, command));
        QVERIFY(r.io->queueisEmpty());
        r.io->getTimeout();
    }

    void v2Commands_data() { commandRows(); }

    // On a connected v2 camera every command completes without a timeout.
    void v2Commands()
    {
        QFETCH(Command, command);
        V2 r;
        r.dev.addChannel(4, "profile", FakeDevice::READ | FakeDevice::LOCK);
        r.dev.addChannel(5, "data", FakeDevice::READ | FakeDevice::WRITE | FakeDevice::DYNAMIC).data = "x";
        r.dev.channel(FakeDevice::STDOUT).data = "hello\n";
        QVERIFY(r.connect());
        QVERIFY(run(r.io, [](OMVSession *io) { io->getFirmwareVersion(); })); // connects the camera
        QVERIFY(run(r.io, command));
        QVERIFY(!r.io->getTimeout());
        QVERIFY(r.io->queueisEmpty());
    }

    void v2CommandsBeforeConnecting_data() { commandRows(); }

    // The v2 camera connects on the first getFirmwareVersion(). Any other command before that
    // completes as a timeout (or does nothing); none of them sticks.
    void v2CommandsBeforeConnecting()
    {
        QFETCH(Command, command);
        V2 r;
        QVERIFY(r.connect());
        QVERIFY(run(r.io, command));
        QVERIFY(r.io->queueisEmpty());
        r.io->getTimeout();
    }

    void v2CommandsOnAFailingCamera_data() { commandRows(); }

    // A connected v2 camera that starts refusing every command: each one completes, as a
    // timeout where it needed an answer, and the camera object is given up -- so the commands
    // after it report a timeout straight away.
    void v2CommandsOnAFailingCamera()
    {
        QFETCH(Command, command);
        V2 r;
        r.dev.addChannel(4, "profile", FakeDevice::READ | FakeDevice::LOCK);
        r.dev.addChannel(5, "data", FakeDevice::READ | FakeDevice::WRITE | FakeDevice::DYNAMIC).data = "x";
        QVERIFY(r.connect());
        QVERIFY(run(r.io, [](OMVSession *io) { io->getFirmwareVersion(); }));
        r.camera([](FakeDevice &d) {
            d.nakNext = 1000;
            d.nakStatus = OMVPStatus::INVALID;
        });
        QVERIFY(run(r.io, command));
        QVERIFY(r.io->queueisEmpty());
        r.io->getTimeout();
        QVERIFY(run(r.io, command)); // and again, now without a camera object
        QVERIFY(r.io->queueisEmpty());
    }

    // One command on a v2 camera that has gone silent: the slow path, through the resync that
    // gets no answer.
    void v2TimesOutOnASilentCamera()
    {
        V2 r;
        QVERIFY(r.connect());
        QVERIFY(run(r.io, [](OMVSession *io) { io->getFirmwareVersion(); }));
        r.camera([](FakeDevice &d) { d.silent = true; });
        // (Not getScriptRunning(): with events, that is answered from the last event, unasked.)
        QSignalSpy started(r.io, &OMVSession::scriptExecDone);
        r.io->scriptExec("print(1)\n");
        QVERIFY(started.wait(30000));
        QVERIFY(r.io->getTimeout());
    }

    // ---- the v1 bootloader's commands ----------------------------------------------------

    void bootloaderCommands()
    {
        Bootloader r;
        QVERIFY(r.open());

        QSignalSpy started(r.io, &OMVSession::gotBootloaderStart);
        r.io->bootloaderStart();
        QVERIFY(started.wait(3000));
        QCOMPARE(started.at(0).at(0).toBool(), true);
        QCOMPARE(started.at(0).at(1).toInt(), V2_BOOTLDR);

        QSignalSpy query(r.io, &OMVSession::bootloaderQueryDone);
        r.io->bootloaderQuery();
        QVERIFY(query.wait(3000));
        QCOMPARE(query.at(0), QVariantList({1, 4, 11}));

        QSignalSpy erased(r.io, &OMVSession::flashEraseDone);
        r.io->flashErase(5);
        QVERIFY(erased.wait(3000));
        QCOMPARE(erased.at(0).at(0).toBool(), true);

        QSignalSpy written(r.io, &OMVSession::flashWriteDone);
        r.io->flashWrite(QByteArray(56, 'f'));
        QVERIFY(written.wait(3000));
        QCOMPARE(written.at(0).at(0).toBool(), true);

        QSignalSpy qErased(r.io, &OMVSession::bootloaderQSPIFEraseDone);
        r.io->bootloaderQSPIFErase(2);
        QVERIFY(qErased.wait(3000));

        QSignalSpy qWritten(r.io, &OMVSession::bootloaderQSPIFWriteDone);
        r.io->bootloaderQSPIFWrite(QByteArray(56, 'q'));
        QVERIFY(qWritten.wait(3000));

        QSignalSpy layout(r.io, &OMVSession::bootloaderQSPIFLayoutDone);
        r.io->bootloaderQSPIFLayout();
        QVERIFY(layout.wait(3000));
        QCOMPARE(layout.at(0), QVariantList({0, 256, 4096}));

        QSignalSpy memtest(r.io, &OMVSession::bootloaderQSPIFMemtestDone);
        r.io->bootloaderQSPIFMemtest();
        QVERIFY(memtest.wait(3000));
        QCOMPARE(memtest.at(0).at(0).toBool(), true);

        QSignalSpy reset(r.io, &OMVSession::bootloaderResetDone);
        r.io->bootloaderReset();
        QVERIFY(reset.wait(3000));
        QCOMPARE(reset.at(0).at(0).toBool(), true);

        QTest::qWait(50); // the writes have no reply: let the last ones arrive
        QCOMPARE(r.dev.erased, QList<uint32_t>({5}));
        QCOMPARE(r.dev.written, QByteArray(56, 'f'));
        QCOMPARE(r.dev.qspifErased, QList<uint32_t>({2}));
        QCOMPARE(r.dev.qspifWritten, QByteArray(56, 'q'));
        QVERIFY(r.dev.resetRequested);
    }

    // A bootloader that doesn't know itself: the start is reported as failed, with what it said.
    void bootloaderWithAnUnknownVersion()
    {
        Bootloader r;
        r.dev.version = 0x12345678;
        QVERIFY(r.open());
        QSignalSpy started(r.io, &OMVSession::gotBootloaderStart);
        r.io->bootloaderStart();
        QVERIFY(started.wait(3000));
        QCOMPARE(started.at(0).at(0).toBool(), false);
        QCOMPARE(started.at(0).at(1).toInt(), 0x12345678);
    }

    void bootloaderFastMode_data()
    {
        QTest::addColumn<bool>("highSpeed");
        QTest::newRow("full speed") << false;
        QTest::newRow("high speed") << true;
    }

    // In fast mode an erase is padded to a full chunk and ends with a QUERY, whose answer is what
    // the host waits for; the chunk is sized for the USB speed.
    void bootloaderFastMode()
    {
        QFETCH(bool, highSpeed);
        Bootloader r;
        QVERIFY(r.open());
        r.io->bootloaderFastMode(true);
        r.io->bootloaderHS(highSpeed);
        const int chunk = highSpeed ? HS_CHUNK_SIZE : FS_CHUNK_SIZE;

        QSignalSpy erased(r.io, &OMVSession::flashEraseDone);
        r.io->flashErase(7);
        QVERIFY(erased.wait(3000));
        QCOMPARE(r.dev.erased, QList<uint32_t>({7}));
        QCOMPARE(r.dev.packetSizes.last(), qsizetype(4 + 4 + (chunk - 4) + 4));

        QSignalSpy qErased(r.io, &OMVSession::bootloaderQSPIFEraseDone);
        r.io->bootloaderQSPIFErase(3);
        QVERIFY(qErased.wait(3000));
        QCOMPARE(r.dev.qspifErased, QList<uint32_t>({3}));

        QSignalSpy written(r.io, &OMVSession::flashWriteDone);
        r.io->flashWrite(QByteArray(chunk, 'f'));
        QVERIFY(written.wait(3000));
        QSignalSpy qWritten(r.io, &OMVSession::bootloaderQSPIFWriteDone);
        r.io->bootloaderQSPIFWrite(QByteArray(chunk, 'q'));
        QVERIFY(qWritten.wait(3000));
        QTest::qWait(50);
        QCOMPARE(r.dev.written.left(chunk), QByteArray(chunk, 'f'));
        QCOMPARE(r.dev.qspifWritten.left(chunk), QByteArray(chunk, 'q'));
    }

    void bootloaderCommandsOnASilentBootloader_data() { bootloaderRows(); }

    // A bootloader that has stopped answering: every command completes, and the ones that wait
    // for an answer fail with the timeout flag.
    void bootloaderCommandsOnASilentBootloader()
    {
        QFETCH(Command, command);
        Bootloader r;
        QVERIFY(r.open());
        r.camera([](FakeV1Bootloader &d) { d.silent = true; });
        QVERIFY(run(r.io, command));
        QVERIFY(r.io->queueisEmpty());
        r.io->getTimeout();
    }

    void bootloaderCommandsOverV2_data() { bootloaderRows(); }

    // The serial bootloader is a v1 thing: in v2 mode its commands report failure, unasked.
    void bootloaderCommandsOverV2()
    {
        QFETCH(Command, command);
        V2 r;
        QVERIFY(r.connect());
        const int before = r.dev.received;
        command(r.io);
        QTest::qWait(50);
        QVERIFY(r.io->queueisEmpty());
        QCOMPARE(r.dev.received, before); // nothing was sent
    }

    // ---- with the port gone ----------------------------------------------------------------

    // After a v1 command times out the port is dropped. Every command after that fails at once,
    // with its failure value and the timeout flag -- camera commands and bootloader commands.
    void v1CommandsWithoutAPort_data()
    {
        commandRows();
        auto row = [](const char *name, Command c) { QTest::newRow(name) << c; };
        row("bootloaderStart", [](OMVSession *io) { io->bootloaderStart(); });
        row("bootloaderReset", [](OMVSession *io) { io->bootloaderReset(); });
        row("bootloaderQuery", [](OMVSession *io) { io->bootloaderQuery(); });
        row("flashErase", [](OMVSession *io) { io->flashErase(4); });
        row("flashWrite", [](OMVSession *io) { io->flashWrite(QByteArray(56, 'f')); });
        row("bootloaderQSPIFErase", [](OMVSession *io) { io->bootloaderQSPIFErase(2); });
        row("bootloaderQSPIFWrite", [](OMVSession *io) { io->bootloaderQSPIFWrite(QByteArray(56, 'q')); });
        row("bootloaderQSPIFLayout", [](OMVSession *io) { io->bootloaderQSPIFLayout(); });
        row("bootloaderQSPIFMemtest", [](OMVSession *io) { io->bootloaderQSPIFMemtest(); });
        row("learnMTU", [](OMVSession *io) { io->learnMTU(); });
    }

    void v1CommandsWithoutAPort()
    {
        QFETCH(Command, command);
        V1 r;
        QVERIFY(r.connect());
        r.io->breakUpGetAttributeCommand(true);
        r.io->breakUpSetAttributeCommand(true);
        r.io->breakUpFBEnable(true);
        r.io->breakUpJPEGEnable(true);
        r.camera([](FakeV1Device &d) { d.silent = true; });
        QVERIFY(run(r.io, [](OMVSession *io) { io->getScriptRunning(); })); // times out: port dropped
        QVERIFY(r.io->getTimeout());

        const qsizetype sent = r.dev.opcodes.size();
        QSignalSpy emptied(r.io, &OMVSession::queueEmpty);
        command(r.io);
        // (The commands that only exist in v2 queue nothing on v1: they answer with a default.)
        const bool queued = !r.io->queueisEmpty();
        QVERIFY(!queued || emptied.wait(8000) || r.io->queueisEmpty());
        QVERIFY(r.io->queueisEmpty());
        QCOMPARE(r.io->getTimeout(), queued);
        QCOMPARE(r.dev.opcodes.size(), sent); // nothing reached the camera
    }
};

QTEST_MAIN(TestSession)
#include "tst_session.moc"
