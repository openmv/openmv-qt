/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2025-2026 OpenMV, LLC.
 *
 * The real ports: OMVNetworkPort over loopback TCP to a simulated camera, and what of
 * OMVSerialPort can be checked without hardware.
 */

#include "fakedevice.h"
#include "testlog.h"
#include "omv_camera.h"
#include "omv_image.h"
#include "omv_port.h"

#include <QtCore/QThread>
#include <QtNetwork/QTcpServer>
#include <QtNetwork/QTcpSocket>
#include <QtSerialPort/QSerialPortInfo>
#include <QtTest/QtTest>

using namespace omv;

// The simulated camera behind a TCP listener, on its own thread -- the protocol calls block.
class DeviceServer : public QObject
{
    Q_OBJECT

public:
    FakeDevice dev;

public slots:
    quint16 start()
    {
        m_server = new QTcpServer(this);
        m_server->listen(QHostAddress::LocalHost, 0);
        connect(m_server, &QTcpServer::newConnection, this, [this] {
            QTcpSocket *s = m_server->nextPendingConnection();
            connect(s, &QTcpSocket::readyRead, s, [this, s] { s->write(dev.feed(s->readAll())); });
        });
        return m_server->serverPort();
    }

private:
    QTcpServer *m_server = nullptr;
};

class TestPorts : public QObject
{
    Q_OBJECT

private slots:
    // A serial port's name makes a serial port. (Needs one on the machine.)
    void factoryMakesSerialPorts()
    {
        const QList<QSerialPortInfo> ports = QSerialPortInfo::availablePorts();
        if (ports.isEmpty()) {
            QSKIP("no serial port on this machine");
        }
        OMVPort *port = OMVPortFactory::createPort(ports.first().portName());
        QCOMPARE(port->portType(), OMVPortType_Serial);
        delete port;
    }

    // A name that isn't a serial port is a network camera.
    void factoryMakesNetworkPorts()
    {
        OMVPort *port = OMVPortFactory::createPort(QStringLiteral("omv-1:192.168.1.2:43985"));
        QCOMPARE(port->portType(), OMVPortType_Network);
        delete port;
    }

    // An application (or a test) can make the ports itself; where it declines, the usual one is made.
    void factoryCreatorHook()
    {
        QStringList asked;
        OMVPortFactory::setCreator([&asked](const QString &name, QObject *parent) -> OMVPort * {
            asked.append(name);
            return name.startsWith(QStringLiteral("mine")) ? new OMVNetworkPort(QStringLiteral("made:1.2.3.4:5"), parent)
                                                           : nullptr;
        });
        OMVPort *mine = OMVPortFactory::createPort(QStringLiteral("mine:1.2.3.4:5"));
        QCOMPARE(mine->portName(), QStringLiteral("made:1.2.3.4:5"));
        delete mine;
        OMVPort *usual = OMVPortFactory::createPort(QStringLiteral("other:1.2.3.4:5"));
        QCOMPARE(usual->portName(), QStringLiteral("other:1.2.3.4:5"));
        delete usual;
        QCOMPARE(asked, QStringList({QStringLiteral("mine:1.2.3.4:5"), QStringLiteral("other:1.2.3.4:5")}));

        OMVPortFactory::setCreator(nullptr);
        OMVPort *plain = OMVPortFactory::createPort(QStringLiteral("mine:1.2.3.4:5"));
        QCOMPARE(plain->portName(), QStringLiteral("mine:1.2.3.4:5"));
        delete plain;
        QCOMPARE(asked.size(), 2);
    }

    void initTestCase()
    {
        enableTestLogging();
        m_server = new DeviceServer;
        m_server->moveToThread(&m_thread);
        m_thread.start();
        QMetaObject::invokeMethod(m_server, "start", Qt::BlockingQueuedConnection,
                                  Q_RETURN_ARG(quint16, m_port));
        QVERIFY(m_port != 0);
    }

    void cleanupTestCase()
    {
        m_thread.quit();
        m_thread.wait();
        delete m_server;
    }

    void networkPortEndToEnd()
    {
        const QString name = QStringLiteral("omv-test:127.0.0.1:%1").arg(m_port);
        OMVPort *port = OMVPortFactory::createPort(name);
        QCOMPARE(port->portType(), OMVPortType_Network);
        QCOMPARE(port->portName(), name);
        QVERIFY(port->reliableTransport());
        QVERIFY(port->fullDuplexTransport());
        QVERIFY(!port->hasVIDPID());
        QCOMPARE(port->getVIDPID(), (QPair<int, int>()));
        QCOMPARE(port->maxPayload(), 4096);
        QCOMPARE(port->readTimeoutMs(), 10000);
        QCOMPARE(port->readStallTimeoutMs(), 5000);
        port->setReadBufferSize(1 << 20);
        QVERIFY(port->setBaudRate(115200));
        QVERIFY(port->setDataTerminalReady(true));
        QVERIFY(port->setRequestToSend(true));

        QVERIFY(port->open(QIODevice::ReadWrite));
        QVERIFY(port->isOpen());
        port->clearError();

        OMVCamera cam(port, true, true, false, true, 2.0, 3, port->maxPayload(), 0.0);
        cam.connect();
        QCOMPARE(cam.cachedSystemInfo().value("firmware_version").toList(), QVariantList({6, 0, 0}));

        cam.exec("print('over tcp')");
        QCOMPARE(m_server->dev.executed.last(), QStringLiteral("print('over tcp')"));

        // A ~150 KB frame: dozens of fragments over the socket.
        m_server->dev.setFrame(FakeDevice::frame(320, 240, PIXFORMAT_RGB565, QByteArray(320 * 240 * 2, 0x42)));
        OMVFrame f;
        QVERIFY(cam.readFrame(f));
        QCOMPARE(f.image.size(), QSize(320, 240));

        port->flush(); // nothing left to write: false, and harmless
        QCOMPARE(port->bytesToWrite(), qint64(0));
        port->waitForBytesWritten(10);
        cam.disconnect();
        delete port;
    }

    void networkPortOpenFailures()
    {
        OMVNetworkPort malformed(QStringLiteral("no-colons"));
        QVERIFY(!malformed.open(QIODevice::ReadWrite));

        OMVNetworkPort badPort(QStringLiteral("x:127.0.0.1:notaport"));
        QVERIFY(!badPort.open(QIODevice::ReadWrite));

        // An address that isn't one: the connection fails. (Not a closed local port: GitHub's macOS
        // runners accept connections to any localhost port, listened on or not.)
        OMVNetworkPort refused(QStringLiteral("x:256.0.0.1:43985"));
        QVERIFY(!refused.open(QIODevice::ReadWrite));
        QVERIFY(!refused.isOpen());
        QVERIFY(!refused.errorString().isEmpty());
        QVERIFY(!refused.waitForReadyRead(1));
        QCOMPARE(refused.bytesAvailable(), qint64(0));
        QVERIFY(refused.readAll().isEmpty());
    }

    void serialPortWithoutHardware()
    {
        OMVSerialPort port(QStringLiteral("openmv-qt-no-such-port"));
        QCOMPARE(port.portType(), OMVPortType_Serial);
        QVERIFY(!port.reliableTransport()); // serial gets ACKs unless it's a known OpenMV Cam
        QCOMPARE(port.readTimeoutMs(), 3000);
        QCOMPARE(port.readStallTimeoutMs(), 1000);
        QVERIFY(!port.hasVIDPID());
        port.setReadBufferSize(4096);
        QCOMPARE(port.baudRate(), OMVSerialPort::DefaultBaudRate); // what OpenMV Cams answer at
        port.setBaudRate(115200);
        QCOMPARE(port.baudRate(), 115200);

        QVERIFY(!port.open(QIODevice::ReadWrite));
        QVERIFY(!port.isOpen());
        QVERIFY(!port.errorString().isEmpty());
        port.clearError();
        QCOMPARE(port.write("x", 1), qint64(-1));
        QCOMPARE(static_cast<OMVPort &>(port).write(QByteArray("abc")), qint64(-1));
        QVERIFY(!port.flush());
        QVERIFY(port.readAll().isEmpty());
        QCOMPARE(port.bytesAvailable(), qint64(0));
        QCOMPARE(port.bytesToWrite(), qint64(0));
        QVERIFY(!port.waitForReadyRead(1));
        QVERIFY(!port.waitForBytesWritten(1));
        QVERIFY(!port.setDataTerminalReady(true));
        QVERIFY(!port.setRequestToSend(true));
        QCOMPARE(port.getVIDPID(), (QPair<int, int>(0, 0)));
    }

private:
    QThread m_thread;
    DeviceServer *m_server = nullptr;
    quint16 m_port = 0;
};

QTEST_GUILESS_MAIN(TestPorts)
#include "tst_ports.moc"
