/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2023-2026 OpenMV, LLC.
 */

#ifndef OMV_SERIAL_PORT_INFO_H
#define OMV_SERIAL_PORT_INFO_H

#include <QMutex>
#include <QSerialPortInfo>

#include <functional>

namespace omv {
namespace session {

class OMVSerialPortInfo
{
public:
    explicit OMVSerialPortInfo();
    explicit OMVSerialPortInfo(const QSerialPortInfo &info);
    OMVSerialPortInfo(const OMVSerialPortInfo &other) = default;
    bool isNull() const { return m_isNull; }
    QString description() const { return m_description; }
    bool hasProductIdentifier() const { return m_hasProductIdentifier; }
    bool hasVendorIdentifier() const { return m_hasVendorIdentifier; }
    QString manufacturer() const { return m_manufacturer; }
    QString portName() const { return m_portName; }
    quint16 productIdentifier() const { return m_productIdentifier; }
    QString serialNumber() const { return m_serialNumber; }
    QString systemLocation() const { return m_systemLocation; }
    quint16 vendorIdentifier() const { return m_vendorIdentifier; }
    OMVSerialPortInfo &operator=(const OMVSerialPortInfo &other) = default;

    // Linux only. QSerialPortInfo there can report the USB hub's IDs and no strings, so the
    // constructor reads the IDs from sysfs and the strings from lsusb. Two parts of that belong
    // to the application: a mutex that, while held elsewhere, makes the constructor skip the work
    // (the OpenMV IDE holds it while dfu-util runs), and running lsusb for a VID/PID, returning
    // its output or a null string on failure. Without the hooks there is no locking and no lsusb.
    using LsusbFunction = std::function<QString(quint16 vendorIdentifier, quint16 productIdentifier)>;
    static void setLinuxHooks(QMutex *busy, const LsusbFunction &lsusb);

    // The system's serial ports, and the one with a given name (null when there is none): what
    // the session itself looks ports up with.
    static QList<OMVSerialPortInfo> availablePorts();
    static OMVSerialPortInfo fromPortName(const QString &portName);

    // For tests, and for ports the system doesn't list: a port described by hand, and a list of
    // such ports to stand in for the system's (a null function restores the system's). On Linux
    // a port described by hand gets the same sysfs and lsusb treatment as a real one, with sysfs
    // read from `sysfsTty` (default "/sys/class/tty/").
    OMVSerialPortInfo(const QString &portName, quint16 vendorIdentifier, quint16 productIdentifier,
                      const QString &serialNumber = QString(), const QString &manufacturer = QString(),
                      const QString &description = QString());
    using PortListFunction = std::function<QList<OMVSerialPortInfo>()>;
    static void setPortListSource(const PortListFunction &ports, const QString &sysfsTty = QString());
private:
    void fixUpOnLinux();
    QSerialPortInfo m_info;
    QString m_portName;
    bool m_isNull;
    QString m_description;
    bool m_hasProductIdentifier;
    bool m_hasVendorIdentifier;
    QString m_manufacturer;
    quint16 m_productIdentifier;
    QString m_serialNumber;
    QString m_systemLocation;
    quint16 m_vendorIdentifier;
};

} // namespace session
} // namespace omv

#endif // OMV_SERIAL_PORT_INFO_H
