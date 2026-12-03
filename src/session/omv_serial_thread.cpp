/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2023-2026 OpenMV, LLC.
 *
 * The serial thread: the object that owns the port and runs a camera on it -- the old (v1)
 * protocol's transport, and the whole of the v2 protocol through OMVCamera -- and the
 * OpenMVPluginSerialPort front that lives on the caller's thread and forwards to it.
 * 
 * Opening and closing the port are here. The v1 transport is in v1/omv_v1_serial.cpp, the
 * v1 bootloader connection in v1/omv_v1_serial_bootloader.cpp, and the v2 commands in
 * omv_serial_thread_v2.cpp.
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

namespace OpenMV {
namespace Internal {

bool isTouchToReset(const QJsonDocument &settings, const MyQSerialPortInfo &port)
{
    bool match = false;

    if (port.hasVendorIdentifier() && port.hasProductIdentifier())
    {
        for (const QJsonValue &value : settings.object().value(QStringLiteral("boards")).toArray())
        {
            QStringList list = value.toObject().value(QStringLiteral("boardVidPid")).toString().split(QStringLiteral(":"));

            if ((list.size() == 2)
            && (port.vendorIdentifier() == list.at(0).toInt(nullptr, 16))
            && (value.toObject().value(QStringLiteral("bootloaderType")).toString() == QStringLiteral("arduino_dfu")))
            {
                QJsonObject bootloaderSettings = value.toObject().value(QStringLiteral("bootloaderSettings")).toObject();

                for (const QJsonValue &value : bootloaderSettings.value(QStringLiteral("touchToResetPids")).toArray())
                {
                    if (port.productIdentifier() == value.toString().toInt(nullptr, 16))
                    {
                        match = true;
                        break;
                    }
                }
            }

            if (match)
            {
                break;
            }
        }
    }

    return match;
}

OpenMVPluginSerialPort_private::OpenMVPluginSerialPort_private(const QJsonDocument &settings,
                                                               QObject *parent) : QObject(parent)
{
    m_idleTimer = new QTimer(this);
    m_port = Q_NULLPTR;
    m_camera = Q_NULLPTR;
    m_v2ProtocolEnabled = false;
    m_probeSawV2 = false;
    m_bootloaderStop = false;
    m_firmwareSettings = settings;

    connect(m_idleTimer, &QTimer::timeout, this, [this]() {
        if (m_v2ProtocolEnabled && m_camera) {
            try {
                if (m_camera->isConnected()) {
                    m_camera->pollEvents();
                }
            } catch (...) {
                // ignore
            }
        }
    });
}

OpenMVPluginSerialPort_private::~OpenMVPluginSerialPort_private() {
    if (m_idleTimer) {
        delete m_idleTimer;
        m_idleTimer = Q_NULLPTR;
    }

    if (m_camera) {
        delete m_camera;
        m_camera = Q_NULLPTR;
    }

    if (m_port) {
        delete m_port;
        m_port = Q_NULLPTR;
    }
}

void OpenMVPluginSerialPort_private::enableV2Protocol(bool enable) {
    if (m_v2ProtocolEnabled != enable) {
        if (enable) {
            m_idleTimer->start(1);
        } else {
            m_idleTimer->stop();
        }
    }

    m_v2ProtocolEnabled = enable;
    emit enableV2ProtocolResponse();
}

void OpenMVPluginSerialPort_private::open(const QString &portName) {
    if (m_camera) {
        delete m_camera;
        m_camera = Q_NULLPTR;
    }

    if (m_port) {
        delete m_port;
        m_port = Q_NULLPTR;
    }

    m_probeSawV2 = false; // a new connection is probed afresh

    m_port = OMVPortFactory::createPort(portName, this);
    // QSerialPort is buggy unless this is set.
    m_port->setReadBufferSize(READ_BUFFER_SIZE);

    MyQSerialPortInfo arduinoPort(QSerialPortInfo(m_port->portName()));

    int baudRate = OPENMVCAM_BAUD_RATE;
    int baudRate2 = OPENMVCAM_BAUD_RATE_2;

    if (isTouchToReset(m_firmwareSettings, arduinoPort)) {
        baudRate = ARDUINO_TTR_BAUD_RATE;
        baudRate2 = ARDUINO_TTR_BAUD_RATE;
    }

    if ((!m_port->setBaudRate(baudRate))
    || (!m_port->open(QIODevice::ReadWrite))
    || (!m_port->setDataTerminalReady(true))) {
        delete m_port;
        m_port = OMVPortFactory::createPort(portName, this);
        // QSerialPort is buggy unless this is set.
        m_port->setReadBufferSize(READ_BUFFER_SIZE);

        if ((!m_port->setBaudRate(baudRate2))
        || (!m_port->open(QIODevice::ReadWrite))
        || (!m_port->setDataTerminalReady(true))) {
            emit openResult(m_port->errorString());
            delete m_port;
            m_port = Q_NULLPTR;
        }
    }

    if (m_port) {
        QJsonObject obj = m_firmwareSettings.object().value(QStringLiteral("protocol")).toObject().
                                                      value(QStringLiteral("v2")).toObject();

        bool crc = true;
        int override_crc = obj.value(QStringLiteral("overrideCRC")).toInt(-1);
        if (override_crc >= 0) crc = bool(override_crc);

        bool seq = true;
        int override_seq = obj.value(QStringLiteral("overrideSEQ")).toInt(-1);
        if (override_seq >= 0) seq = bool(override_seq);

        bool ack = false;
        int override_ack = obj.value(QStringLiteral("overrideACK")).toInt(-1);
        if (override_ack >= 0) ack = bool(override_ack);

        bool events = true;
        int override_events = obj.value(QStringLiteral("overrideEvents")).toInt(-1);
        if (override_events >= 0) events = bool(override_events);

        // Per-port command timeout: serial links respond within their read timeout; a weak WiFi
        // link routinely delays responses past a fixed 2s under hiccups.
        double timeout = m_port ? (m_port->readTimeoutMs() / 1000.0) : 2.0;
        double override_timeout = obj.value(QStringLiteral("overrideTimeout")).toDouble(-1.0);
        if (override_timeout >= 0.0) timeout = override_timeout;

        int max_retry = 3;
        int override_max_retry = obj.value(QStringLiteral("overrideMaxRetry")).toInt(-1);
        if (override_max_retry >= 0) max_retry = override_max_retry;

        int max_payload = 4096;
        int override_max_payload = obj.value(QStringLiteral("overrideMaxPayload")).toInt(-1);
        if (override_max_payload >= 0) max_payload = override_max_payload;

        // Cap to what this transport carries in one packet (see OMVPort::maxPayload()). The device
        // further caps to its own payload budget during caps negotiation.
        max_payload = qMin(max_payload, m_port->maxPayload());

        double drop_rate = 0.0;
        double override_drop_rate = obj.value(QStringLiteral("overrideDropRate")).toDouble(-1.0);
        if (override_drop_rate >= 0.0) drop_rate = override_drop_rate;

        if (m_port->hasVIDPID()) {
            QPair<int, int> vidpid = m_port->getVIDPID();

            for (const QJsonValue &v : m_firmwareSettings.object().value(QStringLiteral("boards")).toArray()) {
                QJsonObject o = v.toObject();
                QStringList bVidPid = o.value(QStringLiteral("boardVidPid")).toString().split(QStringLiteral(":"));
                int vid = bVidPid.at(0).toInt(nullptr, 16);
                int pid = bVidPid.at(1).toInt(nullptr, 16);
                int bPidMask = o.value(QStringLiteral("boardPidMask")).toString().toInt(nullptr, 16);

                if ((vid == vidpid.first) && ((pid & bPidMask) == (vidpid.second & bPidMask))) {
                    // We are connected over USB to a valid camera so we do not need ACKs.
                    m_camera = new OMVCamera(m_port, crc, seq, ack, events,
                                             timeout, max_retry, max_payload, drop_rate);
                    break;
                }
            }
        }

        if (!m_camera) {
            bool reliable = m_port->reliableTransport();
            bool fullDuplex = m_port->fullDuplexTransport();
            // Only enable ACKs on unreliable transports.
            m_camera = new OMVCamera(m_port, crc, seq, ack || !reliable, events && fullDuplex,
                                     timeout, max_retry, max_payload, drop_rate);
        }

        emit openResult(QString());
    }
}

void OpenMVPluginSerialPort_private::close() {
    if (!m_camera || !m_camera->isConnected()) {
        if (m_camera) {
            delete m_camera;
            m_camera = Q_NULLPTR;
        }

        if (m_port) {
            delete m_port;
            m_port = Q_NULLPTR;
        }

        emit closeResponse(true);
        return;
    }

    try {
        m_camera->disconnect();
        m_v2ProtocolEnabled = false;
        m_idleTimer->stop();

        if (m_camera) {
            delete m_camera;
            m_camera = Q_NULLPTR;
        }

        if (m_port) {
            delete m_port;
            m_port = Q_NULLPTR;
        }

        emit closeResponse(false);
    } catch (...) {
        if (m_camera) {
            delete m_camera;
            m_camera = Q_NULLPTR;
        }

        if (m_port) {
            delete m_port;
            m_port = Q_NULLPTR;
        }

        emit closeResponse(true);
    }
}

OpenMVPluginSerialPort::OpenMVPluginSerialPort(const QJsonDocument &settings,
                                               QObject *parent) : QObject(parent)
{
    m_thread = new QThread;
    m_port = new OpenMVPluginSerialPort_private(settings);
    m_port->moveToThread(m_thread);

    // Shared

    connect(this, &OpenMVPluginSerialPort::enableV2Protocol,
            m_port, &OpenMVPluginSerialPort_private::enableV2Protocol);

    connect(m_port, &OpenMVPluginSerialPort_private::enableV2ProtocolResponse,
            this, &OpenMVPluginSerialPort::enableV2ProtocolResponse);

    connect(this, &OpenMVPluginSerialPort::open,
            m_port, &OpenMVPluginSerialPort_private::open);

    connect(m_port, &OpenMVPluginSerialPort_private::openResult,
            this, &OpenMVPluginSerialPort::openResult);

    // V1 protocol
    //
    // Serial thread only implements the transport layer of the protocol.
    // The GUI thread implements the transaction layer.

    connect(this, &OpenMVPluginSerialPort::command,
            m_port, &OpenMVPluginSerialPort_private::command);

    connect(m_port, &OpenMVPluginSerialPort_private::commandResult,
            this, &OpenMVPluginSerialPort::commandResult);

    connect(this, &OpenMVPluginSerialPort::bootloaderStart,
            m_port, &OpenMVPluginSerialPort_private::bootloaderStart);

    connect(this, &OpenMVPluginSerialPort::bootloaderStop,
            m_port, &OpenMVPluginSerialPort_private::bootloaderStop);

    connect(this, &OpenMVPluginSerialPort::bootloaderReset,
            m_port, &OpenMVPluginSerialPort_private::bootloaderReset);

    connect(m_port, &OpenMVPluginSerialPort_private::bootloaderStartResponse,
            this, &OpenMVPluginSerialPort::bootloaderStartResponse);

    connect(m_port, &OpenMVPluginSerialPort_private::bootloaderStopResponse,
            this, &OpenMVPluginSerialPort::bootloaderStopResponse);

    connect(m_port, &OpenMVPluginSerialPort_private::bootloaderResetResponse,
            this, &OpenMVPluginSerialPort::bootloaderResetResponse);

    // V2 protocol
    //
    // Serial thread implements the transport and transaction layer of the protocol.

    connect(this, &OpenMVPluginSerialPort::getMemoryStats,
            m_port, &OpenMVPluginSerialPort_private::getMemoryStats);

    connect(m_port, &OpenMVPluginSerialPort_private::memoryStats,
            this, &OpenMVPluginSerialPort::memoryStats);

    connect(this, &OpenMVPluginSerialPort::getSystemInfo,
            m_port, &OpenMVPluginSerialPort_private::getSystemInfo);

    connect(m_port, &OpenMVPluginSerialPort_private::systemInfo,
            this, &OpenMVPluginSerialPort::systemInfo);

    connect(this, &OpenMVPluginSerialPort::getProtocolStats,
            m_port, &OpenMVPluginSerialPort_private::getProtocolStats);

    connect(m_port, &OpenMVPluginSerialPort_private::protocolStats,
            this, &OpenMVPluginSerialPort::protocolStats);

    connect(this, &OpenMVPluginSerialPort::readChannels,
            m_port, &OpenMVPluginSerialPort_private::readChannels);

    connect(m_port, &OpenMVPluginSerialPort_private::channelsData,
            this, &OpenMVPluginSerialPort::channelsData);

    connect(this, &OpenMVPluginSerialPort::writeChannel,
            m_port, &OpenMVPluginSerialPort_private::writeChannel);

    connect(m_port, &OpenMVPluginSerialPort_private::writeChannelDone,
            this, &OpenMVPluginSerialPort::writeChannelDone);

    connect(this, &OpenMVPluginSerialPort::getFirmwareVersion,
            m_port, &OpenMVPluginSerialPort_private::getFirmwareVersion);

    connect(m_port, &OpenMVPluginSerialPort_private::firmwareVersion,
            this, &OpenMVPluginSerialPort::firmwareVersion);

    connect(this, &OpenMVPluginSerialPort::getJPEGPreferred,
            m_port, &OpenMVPluginSerialPort_private::getJPEGPreferred);

    connect(m_port, &OpenMVPluginSerialPort_private::jpegPreferred,
            this, &OpenMVPluginSerialPort::jpegPreferred);

    connect(this, &OpenMVPluginSerialPort::getFrameReady,
            m_port, &OpenMVPluginSerialPort_private::getFrameReady);

    connect(m_port, &OpenMVPluginSerialPort_private::frameReady,
            this, &OpenMVPluginSerialPort::frameReady);

    connect(this, &OpenMVPluginSerialPort::frameDump,
            m_port, &OpenMVPluginSerialPort_private::frameDump);

    connect(m_port, &OpenMVPluginSerialPort_private::frameBufferData,
            this, &OpenMVPluginSerialPort::frameBufferData);

    connect(m_port, &OpenMVPluginSerialPort_private::cameraFrameRate,
            this, &OpenMVPluginSerialPort::cameraFrameRate);

    connect(this, &OpenMVPluginSerialPort::getArchString,
            m_port, &OpenMVPluginSerialPort_private::getArchString);

    connect(m_port, &OpenMVPluginSerialPort_private::archString,
            this, &OpenMVPluginSerialPort::archString);

    connect(this, &OpenMVPluginSerialPort::scriptExec,
            m_port, &OpenMVPluginSerialPort_private::scriptExec);

    connect(m_port, &OpenMVPluginSerialPort_private::scriptExecDone,
            this, &OpenMVPluginSerialPort::scriptExecDone);

    connect(this, &OpenMVPluginSerialPort::scriptStop,
            m_port, &OpenMVPluginSerialPort_private::scriptStop);

    connect(m_port, &OpenMVPluginSerialPort_private::scriptStopDone,
            this, &OpenMVPluginSerialPort::scriptStopDone);

    connect(this, &OpenMVPluginSerialPort::getScriptRunning,
            m_port, &OpenMVPluginSerialPort_private::getScriptRunning);

    connect(m_port, &OpenMVPluginSerialPort_private::scriptRunning,
            this, &OpenMVPluginSerialPort::scriptRunning);

    connect(this, &OpenMVPluginSerialPort::sysReset,
            m_port, &OpenMVPluginSerialPort_private::sysReset);

    connect(m_port, &OpenMVPluginSerialPort_private::sysResetDone,
            this, &OpenMVPluginSerialPort::sysResetDone);

    connect(this, &OpenMVPluginSerialPort::fbEnable,
            m_port, &OpenMVPluginSerialPort_private::fbEnable);

    connect(this, &OpenMVPluginSerialPort::setStreamSource,
            m_port, &OpenMVPluginSerialPort_private::setStreamSource);

    connect(m_port, &OpenMVPluginSerialPort_private::setStreamSourceDone,
            this, &OpenMVPluginSerialPort::setStreamSourceDone);

    connect(m_port, &OpenMVPluginSerialPort_private::frameBufferFormat,
            this, &OpenMVPluginSerialPort::frameBufferFormat);

    connect(m_port, &OpenMVPluginSerialPort_private::fbEnableDone,
            this, &OpenMVPluginSerialPort::fbEnableDone);

    connect(this, &OpenMVPluginSerialPort::jpegEnable,
            m_port, &OpenMVPluginSerialPort_private::jpegEnable);

    connect(m_port, &OpenMVPluginSerialPort_private::jpegEnableDone,
            this, &OpenMVPluginSerialPort::jpegEnableDone);

    connect(this, &OpenMVPluginSerialPort::getTxBuffer,
            m_port, &OpenMVPluginSerialPort_private::getTxBuffer);

    connect(m_port, &OpenMVPluginSerialPort_private::printData,
            this, &OpenMVPluginSerialPort::printData);

    connect(this, &OpenMVPluginSerialPort::sensorId,
            m_port, &OpenMVPluginSerialPort_private::sensorId);

    connect(m_port, &OpenMVPluginSerialPort_private::sensorIdDone,
            this, &OpenMVPluginSerialPort::sensorIdDone);

    connect(this, &OpenMVPluginSerialPort::getState,
            m_port, &OpenMVPluginSerialPort_private::getState);

    connect(m_port, &OpenMVPluginSerialPort_private::getStateDone,
            this, &OpenMVPluginSerialPort::getStateDone);

    connect(this, &OpenMVPluginSerialPort::readProfile,
            m_port, &OpenMVPluginSerialPort_private::readProfile);

    connect(m_port, &OpenMVPluginSerialPort_private::readProfileDone,
            this, &OpenMVPluginSerialPort::readProfileDone);

    connect(this, &OpenMVPluginSerialPort::setProfileMode,
            m_port, &OpenMVPluginSerialPort_private::setProfileMode);

    connect(m_port, &OpenMVPluginSerialPort_private::setProfileModeDone,
            this, &OpenMVPluginSerialPort::setProfileModeDone);

    connect(this, &OpenMVPluginSerialPort::setEventCounter,
            m_port, &OpenMVPluginSerialPort_private::setEventCounter);

    connect(m_port, &OpenMVPluginSerialPort_private::setEventCounterDone,
            this, &OpenMVPluginSerialPort::setEventCounterDone);

    connect(this, &OpenMVPluginSerialPort::profileReset,
            m_port, &OpenMVPluginSerialPort_private::profileReset);

    connect(m_port, &OpenMVPluginSerialPort_private::profileResetDone,
            this, &OpenMVPluginSerialPort::profileResetDone);

    connect(this, &OpenMVPluginSerialPort::close,
            m_port, &OpenMVPluginSerialPort_private::close);

    connect(m_port, &OpenMVPluginSerialPort_private::closeResponse,
            this, &OpenMVPluginSerialPort::closeResponse);

    // Cleanup

    connect(this, &OpenMVPluginSerialPort::destroyed,
            m_port, &OpenMVPluginSerialPort_private::deleteLater);

    connect(m_port, &OpenMVPluginSerialPort_private::destroyed,
            m_thread, &QThread::quit);

    connect(m_thread, &QThread::finished,
            m_thread, &QThread::deleteLater);

    m_thread->start();
}

void OpenMVPluginSerialPort::terminate()
{
    m_thread->terminate();
}

} // namespace Internal
} // namespace OpenMV
