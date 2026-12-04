/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2023-2026 OpenMV, LLC.
 *
 * The serial thread's side of the old (v1) serial bootloader: finding the bootloader's port
 * as the camera resets and connecting to it.
 * 
 * Runs on the serial thread.
 */

#include "omv_serial_thread.h"
#include "omv_debug.h"
#include "omv_constants.h"
#include "omv_crc.h"

#include <QtCore/QAtomicInt>
#include <QtCore/QDateTime>

#ifdef Q_OS_WIN
#include <windows.h>
#endif
#include "omv_serial_thread_p.h"

namespace omv {
namespace session {

// Reset the camera so that its bootloader runs -- by whichever protocol it speaks -- and let go of
// the port: the camera drops off USB and comes back as the bootloader.
void OMVSerialThreadWorker::resetCameraIntoBootloader(const QJsonObject &obj)
{
    if (m_v2ProtocolEnabled) {
        if (m_camera) {
            try {
                if (!m_camera->isConnected()) {
                    m_camera->connect();
                }

                QThread::msleep(SYS_RESET_TO_BL_START_DELAY);
                m_camera->boot();
                QThread::msleep(SYS_RESET_TO_BL_END_DELAY);
            } catch (...) {
            }
        }
    } else {
        int write_timeout = WRITE_TIMEOUT;
        int override_write_timeout = obj.value(QStringLiteral("overrideWriteTimeout")).toInt(-1);
        if (override_write_timeout >= 0) write_timeout = override_write_timeout;

        int command = __USBDBG_SYS_RESET;
        QByteArray buffer;
        serializeByte(buffer, __USBDBG_CMD);
        serializeByte(buffer, command);
        serializeLong(buffer, int());
        write(buffer, SYS_RESET_START_DELAY, SYS_RESET_END_DELAY, write_timeout);
    }

    if (m_camera) {
        delete m_camera;
        m_camera = Q_NULLPTR;
    }

    if(m_port) {
        delete m_port;
        m_port = Q_NULLPTR;
    }
}

// The serial ports that are an OpenMV bootloader, by USB IDs and serial number.
QStringList OMVSerialThreadWorker::bootloaderPortNames()
{
    QStringList stringList;

    for(const OMVSerialPortInfo &port : OMVSerialPortInfo::availablePorts())
    {
        if(port.hasVendorIdentifier() && (port.vendorIdentifier() == OPENMVCAM_VID)
        && port.hasProductIdentifier() && (port.productIdentifier() == OPENMVCAM_PID)
        && ((port.serialNumber() == QStringLiteral("000000000010")) ||
            (port.serialNumber() == QStringLiteral("000000000011"))))
        {
            stringList.append(port.portName());
        }
    }

    if(isMacHost())
    {
        // GCOVR_EXCL_START: macOS only (the macOS CI job runs it; coverage is measured on Linux)
        stringList = stringList.filter(QStringLiteral("cu"), Qt::CaseInsensitive);
        // GCOVR_EXCL_STOP
    }

    return stringList;
}

// Open the bootloader's port, at the first baud rate that works.
void OMVSerialThreadWorker::openBootloaderPort(const QString &portName)
{
    if(Q_UNLIKELY(m_port))
    {
        // GCOVR_EXCL_START: the port was let go of before the search started
        delete m_port;
        // GCOVR_EXCL_STOP
    }

    m_port = OMVPortFactory::createPort(portName, this);
    // QSerialPort is buggy unless this is set.
    m_port->setReadBufferSize(READ_BUFFER_SIZE);

    if((!m_port->setBaudRate(OPENMVCAM_BAUD_RATE))
    || (!m_port->open(QIODevice::ReadWrite))
    || (!m_port->setDataTerminalReady(true)))
    {
        delete m_port;
        m_port = OMVPortFactory::createPort(portName, this);
        // QSerialPort is buggy unless this is set.
        m_port->setReadBufferSize(READ_BUFFER_SIZE);

        if((!m_port->setBaudRate(OPENMVCAM_BAUD_RATE_2))
        || (!m_port->open(QIODevice::ReadWrite))
        || (!m_port->setDataTerminalReady(true)))
        {
            delete m_port;
            m_port = Q_NULLPTR;
        }
    }
}

// Ask the bootloader to start, repeating the request whenever the link stalls, until it answers
// with its version or the read timeout is up. On success reports it and returns true; otherwise
// drops the port and returns false.
bool OMVSerialThreadWorker::startBootloader(int bootloader_write_timeout, int bootloader_read_timeout, int bootloader_read_stall_timeout)
{
    bool hs = OMVSerialPortInfo::fromPortName(m_port->portName()).serialNumber() == QStringLiteral("000000000010");

    QByteArray buffer;
    serializeLong(buffer, __BOOTLDR_START);
    write(buffer, BOOTLDR_START_START_DELAY, BOOTLDR_START_END_DELAY, bootloader_write_timeout);

    if(m_port)
    {
        QByteArray response;
        int responseLen = BOOTLDR_START_RESPONSE_LEN;
        QElapsedTimer elaspedTimer;
        QElapsedTimer elaspedTimer2;
        elaspedTimer.start();
        elaspedTimer2.start();

        do
        {
            m_port->waitForReadyRead(1);
            response.append(m_port->readAll());

            if((response.size() < responseLen) && elaspedTimer2.hasExpired(bootloader_read_stall_timeout))
            {
                QByteArray data;
                serializeLong(data, __BOOTLDR_START);
                write(data, BOOTLDR_START_START_DELAY, BOOTLDR_START_END_DELAY, bootloader_write_timeout);

                if(m_port)
                {
                    responseLen += BOOTLDR_START_RESPONSE_LEN;
                    elaspedTimer2.restart();
                }
                else
                {
                    break;
                }
            }
        }
        while((response.size() < responseLen) && (!elaspedTimer.hasExpired(bootloader_read_timeout)));

        if(response.size() >= responseLen)
        {
            int result = deserializeLong(response);

            if((result == V1_BOOTLDR)
            || (result == V2_BOOTLDR)
            || (result == V3_BOOTLDR))
            {
                emit bootloaderStartResponse(true, result, hs);
                return true;
            }
        }

        if(m_port)
        {
            delete m_port;
            m_port = Q_NULLPTR;
        }
    }

    return false;
}

void OMVSerialThreadWorker::bootloaderStart(const QString &selectedPort)
{
    QJsonObject obj = m_firmwareSettings.object().value(QStringLiteral("protocol")).toObject().
                      value(QStringLiteral("v1")).toObject();

    m_bootloaderStop = false;

    if(m_port) {
        resetCameraIntoBootloader(obj);
    }

    int bootloader_write_timeout = BOOTLOADER_WRITE_TIMEOUT;
    int override_bootloader_write_timeout = obj.value(QStringLiteral("overrideBootloaderWriteTimeout")).toInt(-1);
    if (override_bootloader_write_timeout >= 0) bootloader_write_timeout = override_bootloader_write_timeout;

    int bootloader_read_timeout = BOOTLOADER_READ_TIMEOUT;
    int override_bootloader_read_timeout = obj.value(QStringLiteral("overrideBootloaderReadTimeout")).toInt(-1);
    if (override_bootloader_read_timeout >= 0) bootloader_read_timeout = override_bootloader_read_timeout;

    int bootloader_read_stall_timeout = BOOTLOADER_READ_STALL_TIMEOUT;
    int override_bootloader_read_stall_timeout = obj.value(QStringLiteral("overrideBootloaderReadStallTimeout")).toInt(-1);
    if (override_bootloader_read_stall_timeout >= 0) bootloader_read_stall_timeout = override_bootloader_read_stall_timeout;

    forever
    {
        QStringList stringList = bootloaderPortNames();

        if(!stringList.isEmpty())
        {
            const QString portName = ((!selectedPort.isEmpty()) && stringList.contains(selectedPort)) ? selectedPort : stringList.first();

            openBootloaderPort(portName);

            if(m_port)
            {
                if(startBootloader(bootloader_write_timeout, bootloader_read_timeout, bootloader_read_stall_timeout))
                {
                    return;
                }
            }
        }

        QCoreApplication::processEvents();

        if(m_bootloaderStop)
        {
            emit bootloaderStartResponse(false, int(), false);
            return;
        }
    }
}

void OMVSerialThreadWorker::bootloaderStop()
{
    m_bootloaderStop = true;
    emit bootloaderStopResponse();
}

void OMVSerialThreadWorker::bootloaderReset()
{
    m_bootloaderStop = false;
    emit bootloaderResetResponse();
}

} // namespace session
} // namespace omv
