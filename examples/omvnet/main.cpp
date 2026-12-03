/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2025-2026 OpenMV, LLC.
 *
 * omvnet: set an OpenMV Cam up for network debugging, and find cameras on the network.
 *
 *     omvnet setup <drive> wifi <ssid> [password]   debug over WiFi
 *     omvnet setup <drive> ethernet                 debug over Ethernet
 *     omvnet setup <drive> disabled                 back to USB debugging
 *     omvnet find [seconds]                         list cameras announcing themselves
 *
 * <drive> is where the camera's USB drive is mounted (E:, /media/user/OPENMV). setup writes the
 * camera's boot.py, keeping any code already in it; reset the camera afterwards. The camera is
 * named after its USB serial number, which setup takes from the OpenMV Cam on USB, or from
 * OMV_SERIAL. Then connect to what find prints, e.g. with omvstream:
 *
 *     omvstream omv-004732634236:192.168.1.20:43985
 */

#include "omv_netdebug.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QSet>
#include <QtCore/QTimer>
#include <QtSerialPort/QSerialPortInfo>

#include <cstdio>

using namespace omv;

namespace {

int usage()
{
    std::fprintf(stderr,
                 "usage: omvnet setup <drive> wifi <ssid> [password]\n"
                 "       omvnet setup <drive> ethernet | disabled\n"
                 "       omvnet find [seconds]\n");
    return 2;
}

// The serial number of the OpenMV Cam on USB (vendor ID 0x37C5).
QString usbSerialNumber()
{
    if (qEnvironmentVariableIsSet("OMV_SERIAL")) {
        return qEnvironmentVariable("OMV_SERIAL");
    }
    for (const QSerialPortInfo &info : QSerialPortInfo::availablePorts()) {
        if (info.hasVendorIdentifier() && info.vendorIdentifier() == 0x37C5) {
            return info.serialNumber();
        }
    }
    return QString();
}

int setup(const QStringList &args)
{
    if (args.size() < 2) {
        return usage();
    }
    const QString path = QDir(args.at(0)).filePath(QStringLiteral("boot.py"));
    const QString mode = args.at(1);

    // Start from the boot.py already there: its settings, and the user's code in it.
    OMVNetworkDebugConfig config;
    QString userCode;
    QFile file(path);
    if (file.open(QIODevice::ReadOnly)) {
        const QString existing = QString::fromUtf8(file.readAll());
        if (!OMVNetworkDebug::parseBootScript(existing, &config, &userCode)) {
            userCode = existing; // somebody's own boot.py: keep all of it, after the agent
        }
        file.close();
    }

    if (mode == QLatin1String("wifi") && args.size() >= 3) {
        config.interface = OMVNetworkDebugConfig::WiFi;
        config.ssid = args.at(2);
        config.password = args.value(3);
    } else if (mode == QLatin1String("ethernet")) {
        config.interface = OMVNetworkDebugConfig::Ethernet;
    } else if (mode == QLatin1String("disabled")) {
        config.interface = OMVNetworkDebugConfig::Disabled;
    } else {
        return usage();
    }

    if (config.serial.isEmpty()) {
        config.serial = usbSerialNumber();
        if (config.serial.isEmpty()) {
            std::fprintf(stderr, "no OpenMV Cam on USB to name the camera after; set OMV_SERIAL\n");
            return 1;
        }
    }

    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)
        || file.write(OMVNetworkDebug::bootScript(config, userCode).toUtf8()) < 0) {
        std::fprintf(stderr, "can't write %s: %s\n", qPrintable(path), qPrintable(file.errorString()));
        return 1;
    }
    file.close();

    if (config.interface == OMVNetworkDebugConfig::Disabled) {
        std::printf("Wrote %s: USB debugging. Reset the camera.\n", qPrintable(path));
    } else {
        std::printf("Wrote %s: the camera will be %s.local. Reset it, then run: omvnet find\n",
                    qPrintable(path), qPrintable(OMVNetworkDebug::hostName(config.serial)));
    }
    return 0;
}

int find(const QStringList &args)
{
    const int seconds = args.isEmpty() ? 5 : args.at(0).toInt();

    OMVNetworkDiscovery discovery;
    QSet<QString> seen;
    QObject::connect(&discovery, &OMVNetworkDiscovery::cameraAnnounced,
                     [&seen](const OMVNetworkCamera &camera) {
        if (!seen.contains(camera.portName())) {
            seen.insert(camera.portName());
            std::printf("%s\n", qPrintable(camera.portName()));
            std::fflush(stdout);
        }
    });
    if (!discovery.start()) {
        std::fprintf(stderr, "can't listen for mDNS on port %d\n", OMVNetworkDebug::MdnsPort);
        return 1;
    }

    QTimer::singleShot(seconds * 1000, qApp, &QCoreApplication::quit);
    QCoreApplication::exec();

    if (seen.isEmpty()) {
        std::fprintf(stderr, "no cameras found in %d s\n", seconds);
        return 1;
    }
    return 0;
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QStringList args = app.arguments().mid(1);
    const QString command = args.isEmpty() ? QString() : args.takeFirst();

    if (command == QLatin1String("setup")) {
        return setup(args);
    }
    if (command == QLatin1String("find")) {
        return find(args);
    }
    return usage();
}
