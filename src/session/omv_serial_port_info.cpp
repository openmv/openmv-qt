/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2023-2026 OpenMV, LLC.
 */

#include <QtCore>

#include "omv_serial_port_info.h"

namespace OpenMV {
namespace Internal {

// The Linux hooks (see the header). Function-local statics: safe to set from a static initializer.
static QMutex *&busyMutex()
{
    static QMutex *mutex = nullptr;
    return mutex;
}

static MyQSerialPortInfo::LsusbFunction &lsusbFunction()
{
    static MyQSerialPortInfo::LsusbFunction function;
    return function;
}

void MyQSerialPortInfo::setLinuxHooks(QMutex *busy, const LsusbFunction &lsusb)
{
    busyMutex() = busy;
    lsusbFunction() = lsusb;
}

MyQSerialPortInfo::MyQSerialPortInfo()
{
    m_info = QSerialPortInfo();
    m_isNull = m_info.isNull();
    m_description = m_info.description();
    m_hasProductIdentifier = m_info.hasProductIdentifier();
    m_hasVendorIdentifier = m_info.hasVendorIdentifier();
    m_manufacturer = m_info.manufacturer();
    m_productIdentifier = m_info.productIdentifier();
    m_serialNumber = m_info.serialNumber();
    m_systemLocation = m_info.systemLocation();
    m_vendorIdentifier = m_info.vendorIdentifier();
}

MyQSerialPortInfo::MyQSerialPortInfo(const QSerialPortInfo &info)
{
    m_info = info;
    m_isNull = info.isNull();
    m_description = info.description();
    m_hasProductIdentifier = info.hasProductIdentifier();
    m_hasVendorIdentifier = info.hasVendorIdentifier();
    m_manufacturer = info.manufacturer();
    m_productIdentifier = info.productIdentifier();
    m_serialNumber = info.serialNumber();
    m_systemLocation = info.systemLocation();
    m_vendorIdentifier = info.vendorIdentifier();

    if (m_isNull) return;

    // The purpose of this class is to work around an issue in QSerialPortInfo
    // where it returns the PID/VID of the USB HUB the serial port is attached
    // to instead of the PID/VID of the serial port itself on linux...

#ifdef Q_OS_LINUX
    if(busyMutex() && !busyMutex()->try_lock()) return;

    QFile file(QStringLiteral("/sys/class/tty/") + info.portName() + "/device/uevent");

    if(file.open(QIODevice::ReadOnly))
    {
        QString bytes = QString::fromLatin1(file.readAll());
        QRegularExpressionMatch m = QRegularExpression(QStringLiteral("PRODUCT=([a-fA-F0-9]+)/([a-fA-F0-9]+)")).match(bytes);

        if(m.hasMatch())
        {
            bool vidOk;
            quint16 vid = m.captured(1).toInt(&vidOk, 16);
            bool pidOk;
            quint16 pid = m.captured(2).toInt(&pidOk, 16);

            if(vidOk) // trust vid we pulled more
            {
                m_hasVendorIdentifier = vidOk;
                m_vendorIdentifier = vid;
            }

            if(pidOk) // trust pid we pulled more
            {
                m_hasProductIdentifier = pidOk;
                m_productIdentifier = pid;
            }
        }
    }

    if(m_hasVendorIdentifier && m_hasProductIdentifier)
    {
        // The application runs lsusb (a null string: it couldn't, or there's no hook).
        QString lsusbOutput = lsusbFunction() ? lsusbFunction()(m_vendorIdentifier, m_productIdentifier) : QString();

        if(!lsusbOutput.isNull())
        {
            QString bytes = lsusbOutput;
            QRegularExpressionMatch m = QRegularExpression(QStringLiteral("iManufacturer\\s+\\d+\\s+(.+?)"
                                                                          "iProduct\\s+\\d+\\s+(.+?)"
                                                                          "iSerial\\s+\\d+\\s+(.+?)"
                                                                          "bNumConfigurations"),
                                                                          QRegularExpression::DotMatchesEverythingOption).match(bytes);

            if(m.hasMatch())
            {
                if(m_manufacturer.isEmpty()) m_manufacturer = m.captured(1).trimmed();
                if(m_description.isEmpty()) m_description = m.captured(2).trimmed();
                if(m_serialNumber.isEmpty()) m_serialNumber = m.captured(3).trimmed();
            }
        }
    }

    if(m_systemLocation.isEmpty()) m_systemLocation = QStringLiteral("/dev/") + info.portName();

    if(busyMutex()) busyMutex()->unlock();
#endif
}

} // namespace Internal
} // namespace OpenMV
