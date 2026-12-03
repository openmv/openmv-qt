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
#include "fakev1device.h"
#include "omv_constants.h"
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

} // namespace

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
};

QTEST_MAIN(TestSession)
#include "tst_session.moc"
