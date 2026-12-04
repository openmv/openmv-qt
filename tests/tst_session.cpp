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
#include "faultyport.h"
#include "omv_constants.h"
#include "omv_debug.h"
#include "omv_image.h"
#include "omv_serial_port_info.h"
#include "omv_session.h"
#include "omv_usb_ids.h"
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

// Long timeouts, for the tests that expect none: the short ones above are for the failure paths,
// and a busy CI machine can stall a healthy exchange past them.
QJsonDocument patient()
{
    return settings(10000, 5.0);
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

// The usual settings with some of one protocol's changed, and perhaps another board table.
QJsonDocument settingsWith(const QString &protocolName, const QJsonObject &changes,
                           const QJsonArray &boards = QJsonArray())
{
    QJsonObject root = settings().object();
    QJsonObject protocol = root.value(QStringLiteral("protocol")).toObject();
    QJsonObject values = protocol.value(protocolName).toObject();
    for (auto it = changes.begin(); it != changes.end(); ++it) {
        values[it.key()] = it.value();
    }
    protocol[protocolName] = values;
    root[QStringLiteral("protocol")] = protocol;
    if (!boards.isEmpty()) {
        root[QStringLiteral("boards")] = boards;
    }
    return QJsonDocument(root);
}

// While one of these lives, every port the session makes is a FaultyPort (see faultyport.h).
// Declare it before the rig, so that it outlives the session's thread.
struct Faults
{
    Faults() { FaultyPort::install(); }
    ~Faults() { FaultyPort::uninstall(); }
    PortFaults *operator->() { return &portFaults(); }
};

// ...and the serial ports the session finds are the ones given here. Also declared before the rig.
struct Ports
{
    ~Ports() { OMVSerialPortInfo::setPortListSource(nullptr); }
    void set(const QList<OMVSerialPortInfo> &list)
    {
        OMVSerialPortInfo::setPortListSource([list] { return list; });
    }
};

// A server's name as a serial port the bootloader search will take: on macOS it only looks at
// the "cu" ports.
QString bootloaderName(const FakeServer &server)
{
    return QStringLiteral("cu.bootloader:127.0.0.1:%1").arg(server.port());
}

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
        // Nothing was queued: on this protocol the command answers with a default, from a
        // zero-length timer. Let that fire.
        QTest::qWait(5);
        return true;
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
        V1 r{patient()};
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
        V1 r{patient()};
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
        V2 r{patient()};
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

    // ---- print output ----------------------------------------------------------------------

    // Print output is text, with a few things woven in: UTF-8 passes through whole; a JPEG can
    // ride along as bytes with the top bit set, six bits each, ended by 0xFE (and the line break
    // after it is dropped); and 0xFF 0x00 starts a three-byte sequence that is skipped.
    void v1PrintOutputParsing()
    {
        V1 r;
        QVERIFY(r.connect());
        QSignalSpy printed(r.io, &OMVSession::printData);
        QSignalSpy empty(r.io, &OMVSession::printEmpty);
        auto print = [&](const QByteArray &text) {
            r.camera([&text](FakeV1Device &d) { d.text = text; });
            printed.clear();
            r.io->getTxBuffer();
            return empty.wait(3000);
        };

        // UTF-8, two to six bytes to a character (five and six are the old, long forms).
        const QByteArray utf8 = "h\xC3\xA9llo \xE2\x82\xAC \xF0\x9F\x98\x80 "
                                "\xF8\x88\x80\x80\x80 \xFC\x84\x80\x80\x80\x80\n";
        QVERIFY(print(utf8));
        QCOMPARE(printed.at(0).at(0).toByteArray(), utf8);

        // A lead byte that nothing follows is dropped; so is a byte that is no lead at all.
        QVERIFY(print("a\xC3" "b\n"));
        QCOMPARE(printed.at(0).at(0).toByteArray(), QByteArray("ab\n"));

        // The skipped sequence, and an 0xFF that doesn't start one.
        QVERIFY(print(QByteArray("a\xFF\0zb\xFF" "c\n", 8)));
        QCOMPARE(printed.at(0).at(0).toByteArray(), QByteArray("abc\n"));
    }

    void v1PrintOutputCarriesFrames_data()
    {
        QTest::addColumn<int>("padding");
        QTest::newRow("whole groups") << 0;
        QTest::newRow("one byte over") << 1;
        QTest::newRow("two bytes over") << 2;
    }

    void v1PrintOutputCarriesFrames()
    {
        QFETCH(int, padding);
        QByteArray j = jpeg(16, 8);
        j.append(QByteArray((3 - (j.size() % 3)) % 3, '\0'));
        j.append(QByteArray(padding, '\0'));

        // Six bits to a byte, top bit set, 0xFE to end; then the line break the camera adds.
        QByteArray text = "before\n";
        qsizetype i = 0;
        for (; i + 3 <= j.size(); i += 3) {
            const int x = uint8_t(j.at(i)) | (uint8_t(j.at(i + 1)) << 8) | (uint8_t(j.at(i + 2)) << 16);
            for (int shift = 0; shift < 24; shift += 6) {
                text.append(char(0x80 | ((x >> shift) & 0x3F)));
            }
        }
        if (j.size() - i == 2) {
            const int x = uint8_t(j.at(i)) | (uint8_t(j.at(i + 1)) << 8);
            for (int shift = 0; shift < 18; shift += 6) {
                text.append(char(0x80 | ((x >> shift) & 0x3F)));
            }
        } else if (j.size() - i == 1) {
            text.append(char(0x80 | (uint8_t(j.at(i)) & 0x3F)));
            text.append(char(0x80 | ((uint8_t(j.at(i)) >> 6) & 0x3F)));
        }
        text.append("\xFE\r\nafter\n");

        V1 r;
        QVERIFY(r.connect());
        r.camera([&text](FakeV1Device &d) { d.text = text; });
        QSignalSpy printed(r.io, &OMVSession::printData);
        QSignalSpy frame(r.io, &OMVSession::frameBufferData);
        QSignalSpy empty(r.io, &OMVSession::printEmpty);
        r.io->getTxBuffer();
        QVERIFY(empty.wait(3000));
        QCOMPARE(frame.size(), 1);
        QCOMPARE(frame.at(0).at(0).value<QPixmap>().size(), QSize(16, 8));
        QCOMPARE(printed.at(0).at(0).toByteArray(), QByteArray("before\nafter\n"));
    }

    // A line without its newline waits for more; if a read then finds nothing more, it is
    // printed as it stands. The same on each way of reading print output.
    void partialLinesAreFlushed_data()
    {
        QTest::addColumn<bool>("v2");
        QTest::addColumn<bool>("viaGetState");
        QTest::newRow("v1 getTxBuffer") << false << false;
        QTest::newRow("v1 getState") << false << true;
        QTest::newRow("v2 getTxBuffer") << true << false;
        QTest::newRow("v2 getState") << true << true;
    }

    void partialLinesAreFlushed()
    {
        QFETCH(bool, v2);
        QFETCH(bool, viaGetState);
        V1 v1Rig;
        V2 v2Rig;
        OMVSession *io = v2 ? v2Rig.io : v1Rig.io;
        QVERIFY(v2 ? v2Rig.connect() : v1Rig.connect());
        if (v2) {
            QVERIFY(run(io, [](OMVSession *s) { s->getFirmwareVersion(); }));
            v2Rig.camera([](FakeDevice &d) { d.channel(FakeDevice::STDOUT).data = "partial"; });
        } else {
            v1Rig.camera([](FakeV1Device &d) { d.text = "partial"; });
        }

        QSignalSpy printed(io, &OMVSession::printData);
        const Command read = viaGetState ? Command([](OMVSession *s) { s->getState(); })
                                         : Command([](OMVSession *s) { s->getTxBuffer(); });
        QVERIFY(run(io, read));
        QCOMPARE(printed.size(), 0);        // no newline yet: held
        QVERIFY(run(io, read));
        QCOMPARE(printed.size(), 1);        // nothing more came: printed as it is
        QCOMPARE(printed.at(0).at(0).toByteArray(), QByteArray("partial"));
        QVERIFY(run(io, read));
        QCOMPARE(printed.size(), 1);
    }

    // Closing prints a held partial line first (v2).
    void v2CloseFlushesAPartialLine()
    {
        V2 r;
        QVERIFY(r.connect());
        QVERIFY(run(r.io, [](OMVSession *s) { s->getFirmwareVersion(); }));
        r.camera([](FakeDevice &d) { d.channel(FakeDevice::STDOUT).data = "partial"; });
        QVERIFY(run(r.io, [](OMVSession *s) { s->getTxBuffer(); }));
        QSignalSpy printed(r.io, &OMVSession::printData);
        QSignalSpy closed(r.io, &OMVSession::closeResponse);
        r.io->close();
        QVERIFY(closed.wait(3000));
        QCOMPARE(printed.size(), 1);
        QCOMPARE(printed.at(0).at(0).toByteArray(), QByteArray("partial"));
    }

    // ---- frames ----------------------------------------------------------------------------

    // A frame whose size is a multiple of the USB packet size is asked for one byte longer: a
    // read that size would end in a zero-length packet, which puts the host out of step.
    void v1FramesOffThePacketSize()
    {
        V1 r;
        QVERIFY(r.connect());
        r.camera([](FakeV1Device &d) { d.opcodes.clear(); d.writes.clear(); d.setFrame(8, 8, 1, QByteArray(64, '\x40')); });
        QSignalSpy frame(r.io, &OMVSession::frameBufferData);
        r.io->frameSizeDump();
        QVERIFY(frame.wait(3000));
        QCOMPARE(frame.at(0).at(0).value<QPixmap>().size(), QSize(8, 8));
        QCOMPARE(r.dev.lastReadLength, uint32_t(65));

        // High-speed USB has 512-byte packets.
        r.io->setHighSpeed(true);
        r.camera([](FakeV1Device &d) { d.setFrame(32, 16, 1, QByteArray(512, '\x40')); });
        r.io->frameSizeDump();
        QVERIFY(frame.wait(3000));
        QCOMPARE(r.dev.lastReadLength, uint32_t(513));
    }

    // A frame size that makes no sense is no frame.
    void v1NonsenseFrameSizes()
    {
        V1 r;
        QVERIFY(r.connect());
        QSignalSpy frame(r.io, &OMVSession::frameBufferData);
        QSignalSpy empty(r.io, &OMVSession::frameBufferEmpty);
        r.camera([](FakeV1Device &d) { d.setFrame(40000, 8, 1, QByteArray(64, '\x40')); });
        r.io->frameSizeDump();
        QVERIFY(empty.wait(3000));
        QCOMPARE(empty.at(0).at(0).toBool(), true);
        QCOMPARE(frame.size(), 0);
        QCOMPARE(r.dev.opcodes.count(uint8_t(0x82)), 0); // never asked for
    }

    // ---- the v1 profiler ---------------------------------------------------------------------

    void v1ReadsProfilerRecords()
    {
        V1 r;
        QVERIFY(r.connect());
        // Two records with one event counter each: 5 x uint32, 2 x uint64, 1 event, 4 spare = 48.
        QByteArray records;
        for (uint32_t n = 1; n <= 2; ++n) {
            for (uint32_t v : {0x08000000u + n, 0x08001000u + n, 7u * n, 1u, 9u}) {
                records.append(reinterpret_cast<const char *>(&v), 4);
            }
            for (uint64_t v : {uint64_t(100) * n, uint64_t(2000) * n, uint64_t(55) * n}) {
                records.append(reinterpret_cast<const char *>(&v), 8);
            }
            records.append(QByteArray(4, '\0'));
        }
        r.camera([&records](FakeV1Device &d) {
            d.profileRecordCount = 2;
            d.profileRecordSize = 48;
            d.profileEventCount = 1;
            d.profileRecords = records;
        });

        QSignalSpy done(r.io, &OMVSession::readProfileDone);
        r.io->readProfile();
        QVERIFY(done.wait(3000));
        const auto got = done.at(0).at(0).value<QList<profile_record_t>>();
        QCOMPARE(got.size(), 2);
        QCOMPARE(got.at(1).address, 0x08000002u);
        QCOMPARE(got.at(1).call_count, 14u);
        QCOMPARE(got.at(1).total_cycles, uint64_t(4000));
        QCOMPARE(got.at(1).events, QList<uint64_t>({110}));

        // Records that add up to a multiple of the packet size: the last one is left behind.
        r.camera([&records](FakeV1Device &d) {
            d.profileRecordCount = 4;
            d.profileRecordSize = 48;   // 192 = 3 x 64
            d.profileRecords = records + records;
        });
        r.io->readProfile();
        QVERIFY(done.wait(3000));
        QCOMPARE(done.at(1).at(0).value<QList<profile_record_t>>().size(), 3);

        // Nothing recorded.
        r.camera([](FakeV1Device &d) { d.profileRecordCount = 0; });
        r.io->readProfile();
        QVERIFY(done.wait(3000));
        QVERIFY(done.at(2).at(0).value<QList<profile_record_t>>().isEmpty());
    }

    // GET_STATE says whether the profiler is on, and whether it has event counters.
    void v1StateReportsTheProfiler()
    {
        V1 r;
        QVERIFY(r.connect());
        QVERIFY(!r.io->getProfileEnabled());
        r.camera([](FakeV1Device &d) { d.profilerEnabled = true; d.hasPmu = true; });
        QVERIFY(run(r.io, [](OMVSession *s) { s->getState(); }));
        QVERIFY(r.io->getProfileEnabled());
    }

    // ---- timeouts part-way through ---------------------------------------------------------

    // A command made of several reads fails as a whole when a later read gets no answer.
    void v1TimesOutPartWay_data()
    {
        QTest::addColumn<int>("silenceOn");
        QTest::addColumn<Command>("command");
        QTest::newRow("frame dump") << 0x82 << Command([](OMVSession *s) { s->frameSizeDump(); });
        QTest::newRow("print read") << 0x8F << Command([](OMVSession *s) { s->getTxBuffer(); });
        QTest::newRow("profile dump") << 0x95 << Command([](OMVSession *s) { s->readProfile(); });
    }

    void v1TimesOutPartWay()
    {
        QFETCH(int, silenceOn);
        QFETCH(Command, command);
        // Reads that may be cut short give up on a stall with what they have; without the stall
        // timeout they fail outright. Both ways end the command.
        for (int stall : {100, 100000}) {
            QJsonDocument doc = settings();
            QJsonObject root = doc.object();
            QJsonObject protocol = root.value(QStringLiteral("protocol")).toObject();
            QJsonObject v1 = protocol.value(QStringLiteral("v1")).toObject();
            v1[QStringLiteral("overrideReadStallTimeout")] = stall;
            protocol[QStringLiteral("v1")] = v1;
            root[QStringLiteral("protocol")] = protocol;

            V1 r{QJsonDocument(root)};
            QVERIFY(r.connect());
            r.camera([silenceOn](FakeV1Device &d) {
                d.silenceOn = uint8_t(silenceOn);
                d.text = "some text\n";
                d.setFrame(8, 4, 1, QByteArray(32, '\x40'));
                d.profileRecordCount = 1;
                d.profileRecordSize = 48;
                d.profileRecords = QByteArray(48, '\0');
            });
            QVERIFY(run(r.io, command));
            QVERIFY(r.io->queueisEmpty());
            r.io->getTimeout();
        }
    }

    // The probe on a camera that says nothing: it is taken for a v1 camera.
    void probeOnASilentCamera_data()
    {
        QTest::addColumn<bool>("split");
        QTest::newRow("whole") << false;
        QTest::newRow("split") << true;
    }

    void probeOnASilentCamera()
    {
        QFETCH(bool, split);
        V1 r;
        r.dev.silent = true;
        QVERIFY(r.open());
        QSignalSpy detected(r.io, &OMVSession::protocolVersionDone);
        r.io->checkProtocolVerison(split);
        QVERIFY(detected.wait(8000));
        QVERIFY(!r.io->v2ProtocolEnabled());
    }

    // Commands queued behind one that times out fail with it, in order -- a close included.
    void v1QueuedCommandsFailTogether()
    {
        V1 r;
        QVERIFY(r.connect());
        r.camera([](FakeV1Device &d) { d.silent = true; });
        QSignalSpy running(r.io, &OMVSession::scriptRunning);
        QSignalSpy sensor(r.io, &OMVSession::sensorIdDone);
        QSignalSpy closed(r.io, &OMVSession::closeResponse);
        QSignalSpy emptied(r.io, &OMVSession::queueEmpty);
        r.io->getScriptRunning();
        r.io->sensorId();
        r.io->close();
        QVERIFY(closed.wait(8000));
        QCOMPARE(running.size(), 1);
        QCOMPARE(sensor.size(), 1);
        QVERIFY(r.io->queueisEmpty());
        QVERIFY(r.io->getTimeout());
    }

    void v1CommandsWithoutAPortInTheOlderForms_data() { commandRows(); }

    // The same as v1CommandsWithoutAPort, for the commands' older (inline argument) forms.
    void v1CommandsWithoutAPortInTheOlderForms()
    {
        QFETCH(Command, command);
        V1 r;
        QVERIFY(r.connect());
        r.camera([](FakeV1Device &d) { d.silent = true; });
        QVERIFY(run(r.io, [](OMVSession *io) { io->getScriptRunning(); }));
        QVERIFY(r.io->getTimeout());
        QVERIFY(run(r.io, command));
        QVERIFY(r.io->queueisEmpty());
        r.io->getTimeout();
    }

    // ---- what is queued ----------------------------------------------------------------------

    // The IDE asks whether a poll is already queued before queueing another.
    void queuedQueries()
    {
        V1 v1;
        QVERIFY(v1.connect());
        struct { Command issue; std::function<bool(OMVSession *)> queued; } v1Polls[] = {
            {[](OMVSession *s) { s->frameSizeDump(); }, [](OMVSession *s) { return s->frameSizeDumpQueued(); }},
            {[](OMVSession *s) { s->getScriptRunning(); }, [](OMVSession *s) { return s->getScriptRunningQueued(); }},
            {[](OMVSession *s) { s->getAttribute(ATTR_CONTRAST); }, [](OMVSession *s) { return s->getAttributeQueued(); }},
            {[](OMVSession *s) { s->getTxBuffer(); }, [](OMVSession *s) { return s->getTxBufferQueued(); }},
            {[](OMVSession *s) { s->getState(); }, [](OMVSession *s) { return s->getStateQueued(); }},
            {[](OMVSession *s) { s->readProfile(); }, [](OMVSession *s) { return s->readProfileQueued(); }},
        };
        for (const auto &poll : v1Polls) {
            QVERIFY(!poll.queued(v1.io));
            QSignalSpy emptied(v1.io, &OMVSession::queueEmpty);
            poll.issue(v1.io);
            QVERIFY(poll.queued(v1.io));
            QVERIFY(emptied.wait(3000));
            QVERIFY(!poll.queued(v1.io));
        }

        V2 v2;
        QVERIFY(v2.connect());
        QVERIFY(run(v2.io, [](OMVSession *s) { s->getFirmwareVersion(); }));
        struct { Command issue; std::function<bool(OMVSession *)> queued; } v2Polls[] = {
            {[](OMVSession *s) { s->frameSizeDump(); }, [](OMVSession *s) { return s->frameSizeDumpQueued(); }},
            {[](OMVSession *s) { s->getScriptRunning(); }, [](OMVSession *s) { return s->getScriptRunningQueued(); }},
            {[](OMVSession *s) { s->getTxBuffer(); }, [](OMVSession *s) { return s->getTxBufferQueued(); }},
            {[](OMVSession *s) { s->getState(); }, [](OMVSession *s) { return s->getStateQueued(); }},
            {[](OMVSession *s) { s->readProfile(); }, [](OMVSession *s) { return s->readProfileQueued(); }},
            {[](OMVSession *s) { s->getMemoryStats(); }, [](OMVSession *s) { return s->getMemoryStatsQueued(); }},
            {[](OMVSession *s) { s->getSystemInfo(); }, [](OMVSession *s) { return s->getSystemInfoQueued(); }},
            {[](OMVSession *s) { s->getProtocolStats(); }, [](OMVSession *s) { return s->getProtocolStatsQueued(); }},
            {[](OMVSession *s) { s->readChannels(); }, [](OMVSession *s) { return s->readChannelsQueued(); }},
        };
        for (const auto &poll : v2Polls) {
            QVERIFY(!poll.queued(v2.io));
            QSignalSpy emptied(v2.io, &OMVSession::queueEmpty);
            poll.issue(v2.io);
            QVERIFY(poll.queued(v2.io));
            QVERIFY(emptied.wait(3000));
            QVERIFY(!poll.queued(v2.io));
        }
    }

    // ---- the v1 debug log names every command ------------------------------------------------

    void v1DebugLogNamesEveryCommand_data() { commandRows(); }

    void v1DebugLogNamesEveryCommand()
    {
        QFETCH(Command, command);
        QStringList lines;
        enableTestLogging(true);
        OMVDebug::setSink([&lines](const QString &l) { lines.append(l); });
        OMVSerialThread::setDebugLevel(3);
        V1 r;
        QVERIFY(r.connect());
        r.io->breakUpGetAttributeCommand(true);
        r.camera([](FakeV1Device &d) {
            d.text = "hello\n";
            d.setFrame(8, 4, 1, QByteArray(32, '\x40'));
            d.profileRecordCount = 1;
            d.profileRecordSize = 48;
            d.profileRecords = QByteArray(48, '\0');
        });
        lines.clear();
        QVERIFY(run(r.io, command));
        OMVSerialThread::setDebugLevel(0);
        // Whatever was sent was logged by name, never by number.
        QVERIFY(!lines.join(QString()).contains(QStringLiteral("0X")));
    }

    // ---- v2: the frame-ready poll -------------------------------------------------------------

    void v2FrameReadyPoll()
    {
        V2 r;
        QVERIFY(r.connect());
        QSignalSpy ready(r.thread, &OMVSerialThread::frameReady);
        emit r.thread->getFrameReady();     // not connected yet: no frame
        QVERIFY(ready.wait(3000));
        QCOMPARE(ready.at(0).at(0).toBool(), false);

        QVERIFY(run(r.io, [](OMVSession *s) { s->getFirmwareVersion(); }));
        QByteArray event;
        r.camera([&event](FakeDevice &d) { event = d.emitEvent(FakeDevice::STREAM_CH, 0xFFFF); });
        r.server.send(event);
        QTest::qWait(50);
        emit r.thread->getFrameReady();
        QVERIFY(ready.wait(3000));
        QCOMPARE(ready.at(1).at(0).toBool(), true);
    }

    // ---- more of v2 ------------------------------------------------------------------------

    void v2ReadsProfilerRecords()
    {
        V2 r;
        FakeDevice::Channel &p = r.dev.addChannel(4, "profile", FakeDevice::READ | FakeDevice::LOCK);
        // One PMU counter: 5 x uint32, 2 x uint64, 1 event, 4 spare = 48 bytes a record.
        QByteArray rec;
        for (uint32_t v : {0x08000100u, 0x08000200u, 7u, 1u, 9u}) {
            rec.append(reinterpret_cast<const char *>(&v), 4);
        }
        for (uint64_t v : {uint64_t(100), uint64_t(2000), uint64_t(55)}) {
            rec.append(reinterpret_cast<const char *>(&v), 8);
        }
        rec.append(QByteArray(4, '\0'));
        p.data = rec + rec;
        p.shape = {2, uint32_t(rec.size())};
        QVERIFY(r.connect());
        QVERIFY(run(r.io, [](OMVSession *s) { s->getFirmwareVersion(); }));

        QSignalSpy done(r.io, &OMVSession::readProfileDone);
        r.io->readProfile();
        QVERIFY(done.wait(3000));
        const auto got = done.at(0).at(0).value<QList<profile_record_t>>();
        QCOMPARE(got.size(), 2);
        QCOMPARE(got.at(0).address, 0x08000100u);
        QCOMPARE(got.at(0).call_count, 7u);
        QCOMPARE(got.at(0).total_cycles, uint64_t(2000));
        QCOMPARE(got.at(0).events, QList<uint64_t>({55}));
    }

    // getState reads print output and a frame in one go, and passes on the frame's own rate.
    void v2StateCarriesAFrameAndItsRate()
    {
        V2 r;
        QVERIFY(r.connect());
        QVERIFY(run(r.io, [](OMVSession *s) { s->getFirmwareVersion(); }));
        QByteArray event;
        r.camera([&event](FakeDevice &d) {
            d.channel(FakeDevice::STDOUT).data = "line\n";
            d.setFrame(FakeDevice::frame(16, 8, omv::PIXFORMAT_JPEG, jpeg(16, 8), true, 42.5f));
            event = d.emitEvent(FakeDevice::STREAM_CH, 0xFFFF);
        });
        r.server.send(event);
        QTest::qWait(50);

        QSignalSpy frame(r.io, &OMVSession::frameBufferData);
        QSignalSpy rate(r.io, &OMVSession::cameraFrameRate);
        QSignalSpy format(r.io, &OMVSession::frameBufferFormat);
        QSignalSpy printed(r.io, &OMVSession::printData);
        QVERIFY(run(r.io, [](OMVSession *s) { s->getState(); }));
        QCOMPARE(frame.size(), 1);
        QCOMPARE(frame.at(0).at(0).value<QPixmap>().size(), QSize(16, 8));
        QCOMPARE(rate.at(0).at(0).toDouble(), 42.5);
        QCOMPARE(format.at(0).at(0).toUInt(), uint(omv::PIXFORMAT_JPEG));
        QCOMPARE(printed.at(0).at(0).toByteArray(), QByteArray("line\n"));
    }

    // A v2 camera that goes silent in the middle of a read: the command ends as a timeout.
    void v2GoesSilentMidRead_data()
    {
        QTest::addColumn<Command>("command");
        // (Each row waits out the port's stall timeout, several seconds: two are enough.)
        QTest::newRow("frame") << Command([](OMVSession *s) { s->frameSizeDump(); });
        QTest::newRow("print output") << Command([](OMVSession *s) { s->getTxBuffer(); });
    }

    void v2GoesSilentMidRead()
    {
        QFETCH(Command, command);
        V2 r;
        r.dev.addChannel(5, "data", FakeDevice::READ | FakeDevice::DYNAMIC).data = "x";
        QVERIFY(r.connect());
        QVERIFY(run(r.io, [](OMVSession *s) { s->getFirmwareVersion(); }));
        QByteArray event;
        r.camera([&event](FakeDevice &d) {
            d.channel(FakeDevice::STDOUT).data = "line\n";
            d.setFrame(FakeDevice::frame(16, 8, omv::PIXFORMAT_JPEG, jpeg(16, 8)));
            event = d.emitEvent(FakeDevice::STREAM_CH, 0xFFFF);
            d.silenceOn = OMVPOpcode::CHANNEL_READ;
        });
        r.server.send(event);
        QTest::qWait(50);
        QSignalSpy emptied(r.io, &OMVSession::queueEmpty);
        command(r.io);
        QVERIFY(emptied.wait(60000) || r.io->queueisEmpty());
        QVERIFY(r.io->queueisEmpty());
        r.io->getTimeout();
    }

    // Detecting again on a link that was v2 and is now a v1 camera turns v2 mode off.
    void detectsV1AfterV2()
    {
        V1 r;
        QVERIFY(r.open());
        QSignalSpy detected(r.io, &OMVSession::protocolVersionDone);
        r.io->forceV2Protocol();
        QVERIFY(detected.wait(3000));
        QVERIFY(r.io->v2ProtocolEnabled());
        r.io->checkProtocolVerison(false);
        QVERIFY(detected.wait(3000));
        QVERIFY(!r.io->v2ProtocolEnabled());
    }

    // ---- more of v1 ------------------------------------------------------------------------

    // Print output whose length is a multiple of the USB packet size is read one byte short (the
    // last byte comes with the next read), for the same reason frames are read one byte long.
    void v1PrintOutputOffThePacketSize()
    {
        V1 r;
        QVERIFY(r.connect());
        const QByteArray text = QByteArray(63, 'x') + '\n'; // 64 bytes
        r.camera([&text](FakeV1Device &d) { d.text = text; });
        QSignalSpy printed(r.io, &OMVSession::printData);
        QVERIFY(run(r.io, [](OMVSession *s) { s->getTxBuffer(); }));
        QCOMPARE(r.dev.lastReadLength, uint32_t(63));
        QCOMPARE(printed.size(), 0); // the newline is still on the camera
        QVERIFY(run(r.io, [](OMVSession *s) { s->getTxBuffer(); }));
        QCOMPARE(printed.at(0).at(0).toByteArray(), text);
    }

    // A held partial line is printed when the read that would have completed it fails.
    void v1PartialLineIsFlushedOnATimeout_data()
    {
        QTest::addColumn<Command>("command");
        QTest::newRow("getTxBuffer") << Command([](OMVSession *s) { s->getTxBuffer(); });
        QTest::newRow("getState") << Command([](OMVSession *s) { s->getState(); });
        QTest::newRow("close") << Command([](OMVSession *s) { s->getScriptRunning(); s->close(); });
    }

    void v1PartialLineIsFlushedOnATimeout()
    {
        QFETCH(Command, command);
        V1 r;
        QVERIFY(r.connect());
        r.camera([](FakeV1Device &d) { d.text = "partial"; });
        QVERIFY(run(r.io, [](OMVSession *s) { s->getTxBuffer(); }));
        r.camera([](FakeV1Device &d) { d.silent = true; });
        QVERIFY(run(r.io, [](OMVSession *s) { s->getScriptRunning(); })); // times out: port dropped

        QSignalSpy printed(r.io, &OMVSession::printData);
        QVERIFY(run(r.io, command));
        QCOMPARE(printed.size(), 1);
        QCOMPARE(printed.at(0).at(0).toByteArray(), QByteArray("partial"));
    }

    // The debug log's names for the commands the table above doesn't send.
    void v1DebugLogNamesTheRest()
    {
        QStringList lines;
        enableTestLogging(true);
        OMVDebug::setSink([&lines](const QString &l) { lines.append(l); });
        OMVSerialThread::setDebugLevel(1);
        V1 r;
        QVERIFY(r.connect());
        lines.clear();
        QVERIFY(run(r.io, [](OMVSession *s) { s->getAttribute(ATTR_CONTRAST); })); // the inline form
        QVERIFY(lines.join(QString()).contains(QStringLiteral("ATTR_READ")));
        OMVSerialThread::setDebugLevel(0);
    }

    // ---- ports that misbehave, and ports with USB IDs ---------------------------------------

    void opensOnTheSecondTry_data()
    {
        QTest::addColumn<QString>("failing");
        QTest::newRow("baud rate") << QStringLiteral("baud");
        QTest::newRow("open") << QStringLiteral("open");
        QTest::newRow("DTR") << QStringLiteral("dtr");
    }

    // A port that won't open at the first baud rate is made again and tried at the second.
    void opensOnTheSecondTry()
    {
        QFETCH(QString, failing);
        Faults f;
        V2 r;
        std::atomic<int> &fault = (failing == QStringLiteral("baud")) ? f->failBaud
                                : (failing == QStringLiteral("open")) ? f->failOpen : f->failDtr;
        fault = 1;
        QVERIFY(r.open());
        QCOMPARE(f->made.load(), 2);

        fault = 2;
        QVERIFY(!r.open());
        QCOMPARE(f->made.load(), 4);
    }

    // An Arduino board that resets into its bootloader when its port is opened at 1200 baud is
    // opened at 1200 baud.
    void touchToResetPortsOpenAtTheirBaudRate()
    {
        QJsonObject arduino;
        arduino[QStringLiteral("boardVidPid")] = QStringLiteral("2341:005B");
        arduino[QStringLiteral("boardPidMask")] = QStringLiteral("00FF");
        arduino[QStringLiteral("bootloaderType")] = QStringLiteral("arduino_dfu");
        QJsonObject bootloaderSettings;
        bootloaderSettings[QStringLiteral("touchToResetPids")] = QJsonArray({QStringLiteral("005B")});
        arduino[QStringLiteral("bootloaderSettings")] = bootloaderSettings;

        Faults f;
        Ports ports;
        V1 r{settingsWith(QStringLiteral("v1"), QJsonObject(), QJsonArray({arduino}))};
        ports.set({OMVSerialPortInfo(r.server.portName(), 0x2341, 0x005B)});
        QVERIFY(r.open());
        QCOMPARE(f->lastBaud.load(), 1200);

        ports.set({OMVSerialPortInfo(r.server.portName(), 0x2341, 0x0070)});
        QVERIFY(r.open());
        QVERIFY(f->lastBaud.load() != 1200);
    }

    void v2LinkSettingsFollowThePort_data()
    {
        QTest::addColumn<int>("vid");
        QTest::addColumn<int>("pid");
        QTest::addColumn<bool>("unreliable");
        QTest::addColumn<bool>("halfDuplex");
        QTest::addColumn<bool>("ack");
        QTest::addColumn<bool>("events");
        QTest::newRow("a known camera on USB") << 0x37C5 << 0x1206 << true << true << false << true;
        QTest::newRow("an unknown USB device") << 0x1234 << 0x5678 << true << false << true << true;
        QTest::newRow("a reliable link") << -1 << -1 << false << false << false << true;
        QTest::newRow("an unreliable link") << -1 << -1 << true << false << true << true;
        QTest::newRow("a half-duplex link") << -1 << -1 << false << true << false << false;
    }

    // ACKs are for links that need them -- not a known OpenMV Cam on USB, whatever the port says
    // of itself -- and events for links that can carry them.
    void v2LinkSettingsFollowThePort()
    {
        QFETCH(int, vid);
        QFETCH(int, pid);
        QFETCH(bool, unreliable);
        QFETCH(bool, halfDuplex);
        QFETCH(bool, ack);
        QFETCH(bool, events);
        Faults f;
        V2 r;
        f->vid = vid;
        f->pid = pid;
        f->unreliable = unreliable;
        f->halfDuplex = halfDuplex;
        QVERIFY(r.connect());
        QSignalSpy version(r.io, &OMVSession::firmwareVersion);
        r.io->getFirmwareVersion();
        QVERIFY(version.wait(5000));
        QCOMPARE(version.at(0), QVariantList({6, 0, 0}));
        QCOMPARE(r.dev.ack, ack);
        QCOMPARE(r.dev.events, events);
    }

    void v2ArchStringFromThePortsIds_data()
    {
        QTest::addColumn<int>("pid");
        QTest::addColumn<QString>("expected");
        QTest::newRow("a board in the table") << 0xABD1 << QStringLiteral("OPENMV4 [M7:111111112222222233333333]");
        QTest::newRow("no such board") << 0x0001 << QString();
    }

    // When the IDs the camera reports aren't in the board table, the port's are looked up.
    void v2ArchStringFromThePortsIds()
    {
        QFETCH(int, pid);
        QFETCH(QString, expected);
        QJsonObject board;
        board[QStringLiteral("boardVidPid")] = QStringLiteral("1209:ABD1");
        board[QStringLiteral("boardPidMask")] = QStringLiteral("FFFF");
        board[QStringLiteral("boardArchString")] = QStringLiteral("OPENMV4");
        board[QStringLiteral("boardType")] = QStringLiteral("M7");

        // An entry without USB IDs (it matches nothing) comes first in the table.
        Faults f;
        V2 r{settingsWith(QStringLiteral("v2"), QJsonObject(), QJsonArray({QJsonObject(), board}))};
        f->vid = 0x1209;
        f->pid = pid;
        QVERIFY(r.connect());
        QVERIFY(run(r.io, [](OMVSession *s) { s->getFirmwareVersion(); }));
        QSignalSpy got(r.io, &OMVSession::archString);
        r.io->getArchString();
        QVERIFY(got.wait(3000));
        QCOMPARE(got.at(0).at(0).toString(), expected);
    }

    void v2SurvivesAPortThatThrows_data()
    {
        QTest::addColumn<bool>("connected");
        QTest::addColumn<bool>("onWrite");
        QTest::addColumn<Command>("command");
        auto row = [](const char *name, bool connected, bool onWrite, Command c) {
            QTest::newRow(name) << connected << onWrite << c;
        };
        row("connecting", false, true, [](OMVSession *s) { s->getFirmwareVersion(); });
        row("channels", true, true, [](OMVSession *s) { s->readChannels(); });
        row("reset", true, true, [](OMVSession *s) { s->sysReset(false); });
        row("reset to the bootloader", true, true, [](OMVSession *s) { s->sysReset(true); });
        row("state", true, true, [](OMVSession *s) { s->getState(); });
        row("script running", true, true, [](OMVSession *s) { s->getScriptRunning(); });
        row("frame", true, true, [](OMVSession *s) { s->frameSizeDump(); });
        row("print output", true, true, [](OMVSession *s) { s->getTxBuffer(); });
        row("arch string", true, false, [](OMVSession *s) { s->getArchString(); });
    }

    // Whatever a port throws ends the command as a failure; it never escapes the serial thread.
    void v2SurvivesAPortThatThrows()
    {
        QFETCH(bool, connected);
        QFETCH(bool, onWrite);
        QFETCH(Command, command);
        QJsonObject board; // not the fake camera's: its arch string needs the port's IDs
        board[QStringLiteral("boardVidPid")] = QStringLiteral("1209:ABD1");
        board[QStringLiteral("boardPidMask")] = QStringLiteral("FFFF");

        Faults f;
        V2 r{settingsWith(QStringLiteral("v2"), QJsonObject(), QJsonArray({board}))};
        f->halfDuplex = true; // no events: the camera is asked for its state every time
        r.dev.addChannel(5, "data", FakeDevice::READ | FakeDevice::DYNAMIC).data = "x";
        QVERIFY(r.connect());
        if (connected) {
            QVERIFY(run(r.io, [](OMVSession *s) { s->getFirmwareVersion(); }));
        }
        (onWrite ? f->throwOnWrite : f->throwOnVidPid) = true;
        QVERIFY(run(r.io, command));
        QVERIFY(r.io->queueisEmpty());
        f->throwOnWrite = false;
        f->throwOnVidPid = false;

        // The session is still there to be closed.
        QSignalSpy closed(r.io, &OMVSession::closeResponse);
        r.io->close();
        QVERIFY(closed.wait(3000));
    }

    void v2IdlePollSurvivesAPortThatThrows()
    {
        Faults f;
        V2 r;
        QVERIFY(r.connect());
        QVERIFY(run(r.io, [](OMVSession *s) { s->getFirmwareVersion(); }));
        f->throwOnRead = true;
        QTest::qWait(50); // the idle poll runs every millisecond
        f->throwOnRead = false;

        QSignalSpy version(r.io, &OMVSession::firmwareVersion);
        r.io->getFirmwareVersion();
        QVERIFY(version.wait(3000));
        QCOMPARE(version.at(0), QVariantList({6, 0, 0}));
    }

    void v2CloseSurvivesAPortThatThrows()
    {
        Faults f;
        V2 r;
        QVERIFY(r.connect());
        QVERIFY(run(r.io, [](OMVSession *s) { s->getFirmwareVersion(); }));
        f->throwOnFlush = 1;
        QSignalSpy closed(r.io, &OMVSession::closeResponse);
        r.io->close();
        QVERIFY(closed.wait(3000));
        QVERIFY(!r.io->v2ProtocolEnabled());
    }

    // Resetting a v2 camera into its bootloader fails: the search for the bootloader starts anyway.
    void bootloaderSearchStartsThoughTheResetThrows()
    {
        Faults f;
        V2 r;
        QVERIFY(r.connect());
        QVERIFY(run(r.io, [](OMVSession *s) { s->getFirmwareVersion(); }));
        f->throwOnWrite = true;
        QSignalSpy started(r.thread, &OMVSerialThread::bootloaderStartResponse);
        emit r.thread->bootloaderStart(QString());
        QTest::qWait(100);
        QCOMPARE(started.size(), 0); // searching
        QVERIFY(!r.dev.bootRequested);
        emit r.thread->bootloaderStop();
        QVERIFY(started.wait(5000));
        QCOMPARE(started.at(0).at(0).toBool(), false);
    }

    void v1WritesThatFail_data()
    {
        QTest::addColumn<bool>("stuck");
        QTest::newRow("cut short") << false;
        QTest::newRow("never drains") << true;
    }

    // A write the port doesn't take whole, or doesn't send in time, costs the port: the command
    // fails, and so does the next.
    void v1WritesThatFail()
    {
        QFETCH(bool, stuck);
        QJsonObject changes;
        changes[QStringLiteral("overrideWriteTimeout")] = 50;
        Faults f;
        V1 r{settingsWith(QStringLiteral("v1"), changes)};
        QVERIFY(r.connect());
        (stuck ? f->stuckWrites : f->shortWrites) = 1;
        QVERIFY(run(r.io, [](OMVSession *s) { s->getScriptRunning(); }));
        QVERIFY(r.io->getTimeout());
        QVERIFY(run(r.io, [](OMVSession *s) { s->getScriptRunning(); }));
        QVERIFY(r.io->getTimeout());
        QCOMPARE(f->made.load(), 1); // not reopened
    }

    void v1WritesThatDrainSlowly()
    {
        Faults f;
        V1 r{patient()};
        QVERIFY(r.connect());
        f->slowDrain = 4;
        QSignalSpy running(r.io, &OMVSession::scriptRunning);
        r.io->getScriptRunning();
        QVERIFY(running.wait(3000));
        QVERIFY(!r.io->getTimeout());
        QCOMPARE(f->slowDrain.load(), 0);
    }

    void v1LearningTheMtuStopsWhenAWriteFails()
    {
        Faults f;
        V1 r;
        QVERIFY(r.connect());
        f->shortWrites = 1;
        QSignalSpy learned(r.io, &OMVSession::learnedMTU);
        r.io->learnMTU();
        QVERIFY(learned.wait(5000));
        QCOMPARE(learned.at(0).at(0).toBool(), false);
        QCOMPARE(r.dev.opcodes.count(uint8_t(0x84)), 0);
    }

    // ---- the search for the v1 bootloader's port ------------------------------------------

    void bootloaderSearchFindsTheBootloader_data()
    {
        QTest::addColumn<QString>("serialNumber");
        QTest::addColumn<bool>("highSpeed");
        QTest::newRow("high speed") << QStringLiteral("000000000010") << true;
        QTest::newRow("full speed") << QStringLiteral("000000000011") << false;
    }

    // The bootloader is the port with OpenMV's USB IDs and one of two serial numbers, which also
    // tell its USB speed. Once it answers the start request its port is the session's.
    void bootloaderSearchFindsTheBootloader()
    {
        QFETCH(QString, serialNumber);
        QFETCH(bool, highSpeed);
        Ports ports;
        Bootloader r;
        ports.set({OMVSerialPortInfo(QStringLiteral("cu.other-vid"), 0x1234, OPENMVCAM_PID, serialNumber),
                   OMVSerialPortInfo(QStringLiteral("cu.other-pid"), OPENMVCAM_VID, 0x1234, serialNumber),
                   OMVSerialPortInfo(QStringLiteral("cu.a-camera"), OPENMVCAM_VID, OPENMVCAM_PID,
                                     QStringLiteral("386B33503432")),
                   OMVSerialPortInfo(bootloaderName(r.server), OPENMVCAM_VID, OPENMVCAM_PID, serialNumber)});

        QSignalSpy started(r.thread, &OMVSerialThread::bootloaderStartResponse);
        emit r.thread->bootloaderStart(QString());
        QVERIFY(started.wait(5000));
        QCOMPARE(started.at(0), QVariantList({true, int(V2_BOOTLDR), highSpeed}));
        QCOMPARE(r.dev.opcodes, QList<uint32_t>({FakeV1Bootloader::START}));

        QSignalSpy query(r.io, &OMVSession::bootloaderQueryDone);
        r.io->bootloaderQuery();
        QVERIFY(query.wait(3000));
        QCOMPARE(query.at(0), QVariantList({1, 4, 11}));
    }

    void bootloaderSearchPrefersTheSelectedPort_data()
    {
        QTest::addColumn<bool>("selectSecond");
        QTest::newRow("the selected port") << true;
        QTest::newRow("the first, when the selected one isn't a bootloader") << false;
    }

    void bootloaderSearchPrefersTheSelectedPort()
    {
        QFETCH(bool, selectSecond);
        Ports ports;
        Bootloader a, b;
        ports.set({OMVSerialPortInfo(bootloaderName(a.server), OPENMVCAM_VID, OPENMVCAM_PID, QStringLiteral("000000000010")),
                   OMVSerialPortInfo(bootloaderName(b.server), OPENMVCAM_VID, OPENMVCAM_PID, QStringLiteral("000000000010"))});

        QSignalSpy started(a.thread, &OMVSerialThread::bootloaderStartResponse);
        emit a.thread->bootloaderStart(selectSecond ? bootloaderName(b.server) : QStringLiteral("cu.not-listed"));
        QVERIFY(started.wait(5000));
        QCOMPARE(started.at(0).at(0).toBool(), true);
        QTest::qWait(30);
        QCOMPARE(a.dev.opcodes.size(), selectSecond ? 0 : 1);
        QCOMPARE(b.dev.opcodes.size(), selectSecond ? 1 : 0);
    }

    // A bootloader slow to answer is asked again when the link stalls; it then owes an answer to
    // each request, and all of them are waited for.
    void bootloaderSearchAsksAgainOnAStall()
    {
        QJsonObject changes;
        changes[QStringLiteral("overrideBootloaderReadStallTimeout")] = 50;
        Ports ports;
        Bootloader r{settingsWith(QStringLiteral("v1"), changes)};
        r.dev.holdStarts = 1;
        ports.set({OMVSerialPortInfo(bootloaderName(r.server), OPENMVCAM_VID, OPENMVCAM_PID, QStringLiteral("000000000010"))});

        QSignalSpy started(r.thread, &OMVSerialThread::bootloaderStartResponse);
        emit r.thread->bootloaderStart(QString());
        QVERIFY(started.wait(5000));
        QCOMPARE(started.at(0), QVariantList({true, int(V2_BOOTLDR), true}));
        QCOMPARE(r.dev.opcodes, QList<uint32_t>({FakeV1Bootloader::START, FakeV1Bootloader::START}));
    }

    void bootloaderSearchOpensOnTheSecondTry_data() { opensOnTheSecondTry_data(); }

    void bootloaderSearchOpensOnTheSecondTry()
    {
        QFETCH(QString, failing);
        Faults f;
        Ports ports;
        Bootloader r;
        ports.set({OMVSerialPortInfo(bootloaderName(r.server), OPENMVCAM_VID, OPENMVCAM_PID, QStringLiteral("000000000010"))});
        std::atomic<int> &fault = (failing == QStringLiteral("baud")) ? f->failBaud
                                : (failing == QStringLiteral("open")) ? f->failOpen : f->failDtr;
        fault = 1;
        QSignalSpy started(r.thread, &OMVSerialThread::bootloaderStartResponse);
        emit r.thread->bootloaderStart(QString());
        QVERIFY(started.wait(5000));
        QCOMPARE(started.at(0).at(0).toBool(), true);
        QCOMPARE(f->made.load(), 2);
    }

    void bootloaderSearchGoesOnAfterAFailure_data()
    {
        QTest::addColumn<QString>("failure");
        for (const char *failure : {"an unknown version", "no answer", "the request can't be written",
                                    "the repeated request can't be written", "the port won't open"}) {
            QTest::newRow(failure) << QString::fromLatin1(failure);
        }
    }

    // A port that turns out not to be a working bootloader is let go of, and the search goes on
    // until it is stopped.
    void bootloaderSearchGoesOnAfterAFailure()
    {
        QFETCH(QString, failure);
        QJsonObject changes;
        changes[QStringLiteral("overrideBootloaderReadTimeout")] = 150;
        changes[QStringLiteral("overrideBootloaderReadStallTimeout")] = 50;
        Faults f;
        Ports ports;
        Bootloader r{settingsWith(QStringLiteral("v1"), changes)};
        if (failure == QStringLiteral("an unknown version")) {
            r.dev.version = 0x12345678;
        } else if (failure == QStringLiteral("no answer")) {
            r.dev.silent = true;
        } else if (failure == QStringLiteral("the request can't be written")) {
            f->shortWrites = 1000000;
        } else if (failure == QStringLiteral("the repeated request can't be written")) {
            r.dev.holdStarts = 1000000;
            f->goodWrites = 1;
            f->shortWrites = 1000000;
        } else {
            f->failBaud = 1000000;
        }
        ports.set({OMVSerialPortInfo(bootloaderName(r.server), OPENMVCAM_VID, OPENMVCAM_PID, QStringLiteral("000000000010"))});

        QSignalSpy started(r.thread, &OMVSerialThread::bootloaderStartResponse);
        emit r.thread->bootloaderStart(QString());
        QTest::qWait(400);
        QCOMPARE(started.size(), 0); // still searching
        QVERIFY(f->made.load() > 1);

        emit r.thread->bootloaderStop();
        QVERIFY(started.wait(5000));
        QCOMPARE(started.at(0).at(0).toBool(), false);
    }

    // ---- the rest ---------------------------------------------------------------------------

    // Bytes that are not a v2 packet -- text, even with the sync word in it -- waiting on the port
    // when the probe starts are thrown away.
    void probeDrainsWhatIsNotAV2Packet()
    {
        V1 r;
        QVERIFY(r.open());
        r.server.send(QByteArray("print output from before\r\n") + QByteArray::fromHex("aad5") + QByteArray(16, 'y'));
        QTest::qWait(50);
        QSignalSpy detected(r.io, &OMVSession::protocolVersionDone);
        r.io->checkProtocolVerison(false);
        QVERIFY(detected.wait(3000));
        QVERIFY(!r.io->v2ProtocolEnabled());
    }

    void probeLogsThatItSawAV2Camera()
    {
        QStringList lines;
        enableTestLogging(true);
        OMVDebug::setSink([&lines](const QString &l) { lines.append(l); });
        OMVSerialThread::setDebugLevel(1);
        {
            V2 r;
            QVERIFY(r.open());
            QByteArray event;
            r.camera([&event](FakeDevice &d) { event = d.emitEvent(FakeDevice::STDOUT, 0xFFFF); });
            r.server.send(event);
            QTest::qWait(50);
            QSignalSpy detected(r.io, &OMVSession::protocolVersionDone);
            r.io->checkProtocolVerison(false);
            QVERIFY(detected.wait(3000));
            QVERIFY(r.io->v2ProtocolEnabled());
        }
        OMVSerialThread::setDebugLevel(0);
        QVERIFY(lines.join(QString()).contains(QStringLiteral("skipping the V1/V2 probe write")));
    }

    void v1CloseFlushesAPartialLine()
    {
        V1 r;
        QVERIFY(r.connect());
        r.camera([](FakeV1Device &d) { d.text = "partial"; });
        QVERIFY(run(r.io, [](OMVSession *s) { s->getTxBuffer(); }));
        QSignalSpy printed(r.io, &OMVSession::printData);
        QSignalSpy closed(r.io, &OMVSession::closeResponse);
        r.io->close();
        QVERIFY(closed.wait(3000));
        QCOMPARE(printed.size(), 1);
        QCOMPARE(printed.at(0).at(0).toByteArray(), QByteArray("partial"));
    }

    // The state reply's size depends on what is known of the camera. A reply sized for what was
    // known when it was asked for, arriving after that changed, is dropped -- but a held partial
    // line is still printed.
    void v1StateReplyOfAnotherSize()
    {
        V1 r;
        QVERIFY(r.connect());
        r.camera([](FakeV1Device &d) { d.text = "partial"; });
        QVERIFY(run(r.io, [](OMVSession *s) { s->getTxBuffer(); }));
        QSignalSpy printed(r.io, &OMVSession::printData);
        QSignalSpy running(r.io, &OMVSession::scriptRunning);
        QVERIFY(run(r.io, [](OMVSession *s) {
            s->getState();
            s->setGetStateVariableSize(true);
            s->setHighSpeed(true);
        }));
        QCOMPARE(running.size(), 0);
        QCOMPARE(printed.size(), 1);
        QCOMPARE(printed.at(0).at(0).toByteArray(), QByteArray("partial"));
    }

    // A held partial line is printed when the read of the text after it fails.
    void v1PrintReadFailsWithALineHeld()
    {
        QJsonObject changes;
        changes[QStringLiteral("overrideReadStallTimeout")] = 100000; // fail, don't settle for less
        V1 r{settingsWith(QStringLiteral("v1"), changes)};
        QVERIFY(r.connect());
        r.camera([](FakeV1Device &d) { d.text = "partial"; });
        QVERIFY(run(r.io, [](OMVSession *s) { s->getTxBuffer(); }));
        r.camera([](FakeV1Device &d) { d.text = "more\n"; d.silenceOn = 0x8F; });
        QSignalSpy printed(r.io, &OMVSession::printData);
        QVERIFY(run(r.io, [](OMVSession *s) { s->getTxBuffer(); }));
        QVERIFY(r.io->getTimeout());
        QCOMPARE(printed.size(), 1);
        QCOMPARE(printed.at(0).at(0).toByteArray(), QByteArray("partial"));
    }

    // ---- every v2 command, in two more states --------------------------------------------

    void v2CommandsWithoutAPort_data() { commandRows(); }

    // v2 mode with no port ever opened: every command ends, as a failure or with a default.
    void v2CommandsWithoutAPort()
    {
        QFETCH(Command, command);
        V2 r;
        QSignalSpy forced(r.io, &OMVSession::protocolVersionDone);
        r.io->forceV2Protocol();
        QVERIFY(forced.wait(3000));
        QVERIFY(run(r.io, command));
        QVERIFY(r.io->queueisEmpty());
        QVERIFY(r.dev.opcodes.isEmpty());
    }

    void v2CommandsQueuedTogether_data() { commandRows(); }

    // Commands issued back to back wait their turn: the queue isn't reported empty in between.
    void v2CommandsQueuedTogether()
    {
        QFETCH(Command, command);
        V2 r;
        r.dev.addChannel(4, "profile", FakeDevice::READ | FakeDevice::LOCK);
        r.dev.addChannel(5, "data", FakeDevice::READ | FakeDevice::WRITE | FakeDevice::DYNAMIC).data = "x";
        QVERIFY(r.connect());
        QVERIFY(run(r.io, [](OMVSession *io) { io->getFirmwareVersion(); }));
        QSignalSpy emptied(r.io, &OMVSession::queueEmpty);
        command(r.io);
        r.io->getFirmwareVersion();
        if (!r.io->queueisEmpty()) {
            QVERIFY(emptied.wait(8000) || r.io->queueisEmpty());
        }
        QTest::qWait(5);
        QVERIFY(r.io->queueisEmpty());
        QVERIFY(emptied.size() <= 1);
    }

    // A v2 camera has no MTU to learn.
    void v2HasNoMtuToLearn()
    {
        V2 r;
        QVERIFY(r.connect());
        QSignalSpy learned(r.io, &OMVSession::learnedMTU);
        r.io->learnMTU();
        QVERIFY(learned.wait(3000));
        QCOMPARE(learned.at(0).at(0).toBool(), true);
    }
};

QTEST_MAIN(TestSession)
#include "tst_session.moc"
