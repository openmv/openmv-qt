/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2025-2026 OpenMV, LLC.
 *
 * OMVSerialPortInfo: ports described by hand, a list standing in for the system's, and -- on
 * Linux -- the USB IDs read from sysfs and the strings read from lsusb, with both faked.
 */

#include "omv_serial_port_info.h"
#include "omv_serial_thread.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTemporaryDir>
#include <QtTest/QtTest>

using namespace omv::session;

namespace {

// A sysfs tty directory with one port in it, whose uevent file holds `uevent`.
struct Sysfs
{
    QTemporaryDir dir;

    QString path() const { return dir.path() + QLatin1Char('/'); }

    void add(const QString &port, const QByteArray &uevent)
    {
        QDir().mkpath(path() + port + QStringLiteral("/device"));
        QFile file(path() + port + QStringLiteral("/device/uevent"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(uevent);
    }
};

const char lsusbText[] =
    "Device Descriptor:\n"
    "  idVendor           0x37c5 \n"
    "  iManufacturer           1 OpenMV\n"
    "  iProduct                2 OpenMV Cam N6\n"
    "  iSerial                 3 ABC123\n"
    "  bNumConfigurations      1\n";

} // namespace

class TestPortInfo : public QObject
{
    Q_OBJECT

private slots:
    void cleanup()
    {
        OMVSerialPortInfo::setPortListSource(nullptr);
        OMVSerialPortInfo::setLinuxHooks(nullptr, nullptr);
    }

    void noPort()
    {
        const OMVSerialPortInfo none;
        QVERIFY(none.isNull());
        QVERIFY(!none.hasVendorIdentifier());
        QVERIFY(!none.hasProductIdentifier());
        QCOMPARE(none.vendorIdentifier(), quint16(0));
        QCOMPARE(none.productIdentifier(), quint16(0));
        QVERIFY(none.portName().isEmpty());
        QVERIFY(none.description().isEmpty());
        QVERIFY(none.manufacturer().isEmpty());
        QVERIFY(none.serialNumber().isEmpty());
        QVERIFY(none.systemLocation().isEmpty());

        QVERIFY(OMVSerialPortInfo(QSerialPortInfo()).isNull());
        QVERIFY(OMVSerialPortInfo::fromPortName(QStringLiteral("no-such-port")).isNull());
        OMVSerialPortInfo::availablePorts(); // whatever this machine has
    }

    void describedByHand()
    {
        const OMVSerialPortInfo port(QStringLiteral("ttyTEST0"), 0x37C5, 0x1206, QStringLiteral("S1"),
                                     QStringLiteral("OpenMV"), QStringLiteral("Cam"));
        QVERIFY(!port.isNull());
        QCOMPARE(port.portName(), QStringLiteral("ttyTEST0"));
        QVERIFY(port.hasVendorIdentifier());
        QVERIFY(port.hasProductIdentifier());
        QCOMPARE(port.vendorIdentifier(), quint16(0x37C5));
        QCOMPARE(port.productIdentifier(), quint16(0x1206));
        QCOMPARE(port.serialNumber(), QStringLiteral("S1"));
        QCOMPARE(port.manufacturer(), QStringLiteral("OpenMV"));
        QCOMPARE(port.description(), QStringLiteral("Cam"));
#ifdef Q_OS_LINUX
        QCOMPARE(port.systemLocation(), QStringLiteral("/dev/ttyTEST0"));
#endif
        OMVSerialPortInfo copy;
        copy = port;
        QCOMPARE(copy.portName(), port.portName());
    }

    void aListInPlaceOfTheSystems()
    {
        const OMVSerialPortInfo a(QStringLiteral("portA"), 1, 2), b(QStringLiteral("portB"), 3, 4);
        OMVSerialPortInfo::setPortListSource([&] { return QList<OMVSerialPortInfo>({a, b}); });
        QCOMPARE(OMVSerialPortInfo::availablePorts().size(), 2);
        QCOMPARE(OMVSerialPortInfo::fromPortName(QStringLiteral("portB")).vendorIdentifier(), quint16(3));
        QVERIFY(OMVSerialPortInfo::fromPortName(QStringLiteral("portC")).isNull());

        OMVSerialPortInfo::setPortListSource(nullptr);
        QVERIFY(OMVSerialPortInfo::fromPortName(QStringLiteral("portB")).isNull());
    }

    // An Arduino board that is reset into its bootloader by opening its port at 1200 baud.
    void touchToReset()
    {
        QJsonObject arduino;
        arduino[QStringLiteral("boardVidPid")] = QStringLiteral("2341:005B");
        arduino[QStringLiteral("bootloaderType")] = QStringLiteral("arduino_dfu");
        QJsonObject bootloaderSettings;
        bootloaderSettings[QStringLiteral("touchToResetPids")] = QJsonArray({QStringLiteral("025B"), QStringLiteral("005B")});
        arduino[QStringLiteral("bootloaderSettings")] = bootloaderSettings;
        QJsonObject openmv;
        openmv[QStringLiteral("boardVidPid")] = QStringLiteral("37C5:1206");
        QJsonObject nameless; // no IDs at all
        QJsonObject otherLoader;
        otherLoader[QStringLiteral("boardVidPid")] = QStringLiteral("2341:0070");
        otherLoader[QStringLiteral("bootloaderType")] = QStringLiteral("bossac");
        QJsonObject root;
        root[QStringLiteral("boards")] = QJsonArray({nameless, openmv, otherLoader, arduino});
        const QJsonDocument settings(root);

        QVERIFY(isTouchToReset(settings, OMVSerialPortInfo(QStringLiteral("p"), 0x2341, 0x005B)));
        QVERIFY(isTouchToReset(settings, OMVSerialPortInfo(QStringLiteral("p"), 0x2341, 0x025B)));
        QVERIFY(!isTouchToReset(settings, OMVSerialPortInfo(QStringLiteral("p"), 0x2341, 0x0070)));
        QVERIFY(!isTouchToReset(settings, OMVSerialPortInfo(QStringLiteral("p"), 0x37C5, 0x1206)));
        QVERIFY(!isTouchToReset(settings, OMVSerialPortInfo())); // no IDs to go by
        QVERIFY(!isTouchToReset(QJsonDocument(), OMVSerialPortInfo(QStringLiteral("p"), 0x2341, 0x005B)));
    }

    // QSerialPortInfo can report the hub's IDs: the ones in sysfs are trusted over it.
    void linuxReadsTheIdsFromSysfs()
    {
#ifndef Q_OS_LINUX
        QSKIP("Linux only");
#endif
        Sysfs sysfs;
        sysfs.add(QStringLiteral("ttyACM7"), "MAJOR=166\nPRODUCT=37c5/1206/200\nTYPE=2/0/0\n");
        sysfs.add(QStringLiteral("ttyACM8"), "MAJOR=166\nTYPE=2/0/0\n");
        sysfs.add(QStringLiteral("ttyACM9"), "PRODUCT=fffffffff/fffffffff/200\n"); // not numbers that fit
        OMVSerialPortInfo::setPortListSource(nullptr, sysfs.path());

        const OMVSerialPortInfo fixed(QStringLiteral("ttyACM7"), 0x1D6B, 0x0002);
        QCOMPARE(fixed.vendorIdentifier(), quint16(0x37C5));
        QCOMPARE(fixed.productIdentifier(), quint16(0x1206));

        for (const char *name : {"ttyACM8", "ttyACM9", "ttyNOTTHERE"}) {
            const OMVSerialPortInfo kept(QString::fromLatin1(name), 0x1D6B, 0x0002);
            QCOMPARE(kept.vendorIdentifier(), quint16(0x1D6B));
            QCOMPARE(kept.productIdentifier(), quint16(0x0002));
        }
    }

    // The strings QSerialPortInfo left empty come from lsusb, which the application runs.
    void linuxReadsTheStringsFromLsusb()
    {
#ifndef Q_OS_LINUX
        QSKIP("Linux only");
#endif
        QList<QPair<quint16, quint16>> asked;
        QString answer = QString::fromLatin1(lsusbText);
        OMVSerialPortInfo::setLinuxHooks(nullptr, [&](quint16 vid, quint16 pid) {
            asked.append({vid, pid});
            return answer;
        });

        const OMVSerialPortInfo filled(QStringLiteral("ttyACM7"), 0x37C5, 0x1206);
        QCOMPARE(asked, (QList<QPair<quint16, quint16>>({{0x37C5, 0x1206}})));
        QCOMPARE(filled.manufacturer(), QStringLiteral("OpenMV"));
        QCOMPARE(filled.description(), QStringLiteral("OpenMV Cam N6"));
        QCOMPARE(filled.serialNumber(), QStringLiteral("ABC123"));

        // What was already known is kept.
        const OMVSerialPortInfo kept(QStringLiteral("ttyACM7"), 0x37C5, 0x1206, QStringLiteral("S"),
                                     QStringLiteral("M"), QStringLiteral("D"));
        QCOMPARE(kept.serialNumber(), QStringLiteral("S"));
        QCOMPARE(kept.manufacturer(), QStringLiteral("M"));
        QCOMPARE(kept.description(), QStringLiteral("D"));

        // Output without the strings, and lsusb failing (a null string): nothing is filled in.
        answer = QStringLiteral("Bus 001 Device 002: ID 37c5:1206\n");
        QVERIFY(OMVSerialPortInfo(QStringLiteral("ttyACM7"), 0x37C5, 0x1206).manufacturer().isEmpty());
        answer = QString();
        QVERIFY(OMVSerialPortInfo(QStringLiteral("ttyACM7"), 0x37C5, 0x1206).manufacturer().isEmpty());
    }

    // While the application holds the mutex (the OpenMV IDE does while dfu-util runs) the port is
    // left as QSerialPortInfo described it.
    void linuxSkipsTheWorkWhileBusy()
    {
#ifndef Q_OS_LINUX
        QSKIP("Linux only");
#endif
        QMutex busy;
        int asked = 0;
        OMVSerialPortInfo::setLinuxHooks(&busy, [&](quint16, quint16) {
            ++asked;
            return QString::fromLatin1(lsusbText);
        });

        busy.lock();
        const OMVSerialPortInfo skipped(QStringLiteral("ttyACM7"), 0x37C5, 0x1206);
        busy.unlock();
        QCOMPARE(asked, 0);
        QVERIFY(skipped.systemLocation().isEmpty());

        const OMVSerialPortInfo done(QStringLiteral("ttyACM7"), 0x37C5, 0x1206);
        QCOMPARE(asked, 1);
        QCOMPARE(done.systemLocation(), QStringLiteral("/dev/ttyACM7"));
        QVERIFY(busy.tryLock()); // and it was let go of
        busy.unlock();
    }
};

QTEST_MAIN(TestPortInfo)
#include "tst_portinfo.moc"
