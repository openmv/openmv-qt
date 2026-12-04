/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2023-2026 OpenMV, LLC.
 *
 * The serial thread: the object that owns the port and runs a camera on it -- the old (v1)
 * protocol's transport, and the whole of the v2 protocol through OMVCamera -- and the
 * OMVSerialThread front that lives on the caller's thread and forwards to it.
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

namespace omv {
namespace session {

bool isTouchToReset(const QJsonDocument &settings, const OMVSerialPortInfo &port)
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

OMVSerialThreadWorker::OMVSerialThreadWorker(const QJsonDocument &settings,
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

OMVSerialThreadWorker::~OMVSerialThreadWorker() {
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

void OMVSerialThreadWorker::enableV2Protocol(bool enable) {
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

// Make the OMVCamera that runs the v2 protocol on the open port, with the settings document's
// overrides applied. ACKs are only for links that need them: not a known OpenMV Cam on USB, and
// not a reliable transport.
void OMVSerialThreadWorker::createCamera()
{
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
            if (bVidPid.size() != 2) continue; // an entry without USB IDs matches nothing
            int vid = bVidPid.at(0).toInt(nullptr, 16);
            int pid = bVidPid.at(1).toInt(nullptr, 16);
            int bPidMask = o.value(QStringLiteral("boardPidMask")).toString().toInt(nullptr, 16);

            if ((vid == vidpid.first) && ((pid & bPidMask) == (vidpid.second & bPidMask))) {
                // We are connected over USB to a valid camera so we do not need ACKs.
                m_camera = new OMVCamera(m_port, crc, seq, ack, events, // GCOVR_EXCL_LINE: counted on the next line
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
}

void OMVSerialThreadWorker::open(const QString &portName) {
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

    OMVSerialPortInfo arduinoPort = OMVSerialPortInfo::fromPortName(m_port->portName());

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
        createCamera();

        emit openResult(QString());
    }
}

void OMVSerialThreadWorker::close() {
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

OMVSerialThread::OMVSerialThread(const QJsonDocument &settings,
                                               QObject *parent) : QObject(parent)
{
    m_thread = new QThread;
    m_port = new OMVSerialThreadWorker(settings);
    m_port->moveToThread(m_thread);

    // Shared

    connect(this, &OMVSerialThread::enableV2Protocol,
            m_port, &OMVSerialThreadWorker::enableV2Protocol);

    connect(m_port, &OMVSerialThreadWorker::enableV2ProtocolResponse,
            this, &OMVSerialThread::enableV2ProtocolResponse);

    connect(this, &OMVSerialThread::open,
            m_port, &OMVSerialThreadWorker::open);

    connect(m_port, &OMVSerialThreadWorker::openResult,
            this, &OMVSerialThread::openResult);

    // V1 protocol
    //
    // Serial thread only implements the transport layer of the protocol.
    // The GUI thread implements the transaction layer.

    connect(this, &OMVSerialThread::command,
            m_port, &OMVSerialThreadWorker::command);

    connect(m_port, &OMVSerialThreadWorker::commandResult,
            this, &OMVSerialThread::commandResult);

    connect(this, &OMVSerialThread::bootloaderStart,
            m_port, &OMVSerialThreadWorker::bootloaderStart);

    connect(this, &OMVSerialThread::bootloaderStop,
            m_port, &OMVSerialThreadWorker::bootloaderStop);

    connect(this, &OMVSerialThread::bootloaderReset,
            m_port, &OMVSerialThreadWorker::bootloaderReset);

    connect(m_port, &OMVSerialThreadWorker::bootloaderStartResponse,
            this, &OMVSerialThread::bootloaderStartResponse);

    connect(m_port, &OMVSerialThreadWorker::bootloaderStopResponse,
            this, &OMVSerialThread::bootloaderStopResponse);

    connect(m_port, &OMVSerialThreadWorker::bootloaderResetResponse,
            this, &OMVSerialThread::bootloaderResetResponse);

    // V2 protocol
    //
    // Serial thread implements the transport and transaction layer of the protocol.

    connect(this, &OMVSerialThread::getMemoryStats,
            m_port, &OMVSerialThreadWorker::getMemoryStats);

    connect(m_port, &OMVSerialThreadWorker::memoryStats,
            this, &OMVSerialThread::memoryStats);

    connect(this, &OMVSerialThread::getSystemInfo,
            m_port, &OMVSerialThreadWorker::getSystemInfo);

    connect(m_port, &OMVSerialThreadWorker::systemInfo,
            this, &OMVSerialThread::systemInfo);

    connect(this, &OMVSerialThread::getProtocolStats,
            m_port, &OMVSerialThreadWorker::getProtocolStats);

    connect(m_port, &OMVSerialThreadWorker::protocolStats,
            this, &OMVSerialThread::protocolStats);

    connect(this, &OMVSerialThread::readChannels,
            m_port, &OMVSerialThreadWorker::readChannels);

    connect(m_port, &OMVSerialThreadWorker::channelsData,
            this, &OMVSerialThread::channelsData);

    connect(this, &OMVSerialThread::writeChannel,
            m_port, &OMVSerialThreadWorker::writeChannel);

    connect(m_port, &OMVSerialThreadWorker::writeChannelDone,
            this, &OMVSerialThread::writeChannelDone);

    connect(this, &OMVSerialThread::getFirmwareVersion,
            m_port, &OMVSerialThreadWorker::getFirmwareVersion);

    connect(m_port, &OMVSerialThreadWorker::firmwareVersion,
            this, &OMVSerialThread::firmwareVersion);

    connect(this, &OMVSerialThread::getJPEGPreferred,
            m_port, &OMVSerialThreadWorker::getJPEGPreferred);

    connect(m_port, &OMVSerialThreadWorker::jpegPreferred,
            this, &OMVSerialThread::jpegPreferred);

    connect(this, &OMVSerialThread::getFrameReady,
            m_port, &OMVSerialThreadWorker::getFrameReady);

    connect(m_port, &OMVSerialThreadWorker::frameReady,
            this, &OMVSerialThread::frameReady);

    connect(this, &OMVSerialThread::frameDump,
            m_port, &OMVSerialThreadWorker::frameDump);

    connect(m_port, &OMVSerialThreadWorker::frameBufferData,
            this, &OMVSerialThread::frameBufferData);

    connect(m_port, &OMVSerialThreadWorker::cameraFrameRate,
            this, &OMVSerialThread::cameraFrameRate);

    connect(this, &OMVSerialThread::getArchString,
            m_port, &OMVSerialThreadWorker::getArchString);

    connect(m_port, &OMVSerialThreadWorker::archString,
            this, &OMVSerialThread::archString);

    connect(this, &OMVSerialThread::scriptExec,
            m_port, &OMVSerialThreadWorker::scriptExec);

    connect(m_port, &OMVSerialThreadWorker::scriptExecDone,
            this, &OMVSerialThread::scriptExecDone);

    connect(this, &OMVSerialThread::scriptStop,
            m_port, &OMVSerialThreadWorker::scriptStop);

    connect(m_port, &OMVSerialThreadWorker::scriptStopDone,
            this, &OMVSerialThread::scriptStopDone);

    connect(this, &OMVSerialThread::getScriptRunning,
            m_port, &OMVSerialThreadWorker::getScriptRunning);

    connect(m_port, &OMVSerialThreadWorker::scriptRunning,
            this, &OMVSerialThread::scriptRunning);

    connect(this, &OMVSerialThread::sysReset,
            m_port, &OMVSerialThreadWorker::sysReset);

    connect(m_port, &OMVSerialThreadWorker::sysResetDone,
            this, &OMVSerialThread::sysResetDone);

    connect(this, &OMVSerialThread::fbEnable,
            m_port, &OMVSerialThreadWorker::fbEnable);

    connect(this, &OMVSerialThread::setStreamSource,
            m_port, &OMVSerialThreadWorker::setStreamSource);

    connect(m_port, &OMVSerialThreadWorker::setStreamSourceDone,
            this, &OMVSerialThread::setStreamSourceDone);

    connect(m_port, &OMVSerialThreadWorker::frameBufferFormat,
            this, &OMVSerialThread::frameBufferFormat);

    connect(m_port, &OMVSerialThreadWorker::fbEnableDone,
            this, &OMVSerialThread::fbEnableDone);

    connect(this, &OMVSerialThread::jpegEnable,
            m_port, &OMVSerialThreadWorker::jpegEnable);

    connect(m_port, &OMVSerialThreadWorker::jpegEnableDone,
            this, &OMVSerialThread::jpegEnableDone);

    connect(this, &OMVSerialThread::getTxBuffer,
            m_port, &OMVSerialThreadWorker::getTxBuffer);

    connect(m_port, &OMVSerialThreadWorker::printData,
            this, &OMVSerialThread::printData);

    connect(this, &OMVSerialThread::sensorId,
            m_port, &OMVSerialThreadWorker::sensorId);

    connect(m_port, &OMVSerialThreadWorker::sensorIdDone,
            this, &OMVSerialThread::sensorIdDone);

    connect(this, &OMVSerialThread::getState,
            m_port, &OMVSerialThreadWorker::getState);

    connect(m_port, &OMVSerialThreadWorker::getStateDone,
            this, &OMVSerialThread::getStateDone);

    connect(this, &OMVSerialThread::readProfile,
            m_port, &OMVSerialThreadWorker::readProfile);

    connect(m_port, &OMVSerialThreadWorker::readProfileDone,
            this, &OMVSerialThread::readProfileDone);

    connect(this, &OMVSerialThread::setProfileMode,
            m_port, &OMVSerialThreadWorker::setProfileMode);

    connect(m_port, &OMVSerialThreadWorker::setProfileModeDone,
            this, &OMVSerialThread::setProfileModeDone);

    connect(this, &OMVSerialThread::setEventCounter,
            m_port, &OMVSerialThreadWorker::setEventCounter);

    connect(m_port, &OMVSerialThreadWorker::setEventCounterDone,
            this, &OMVSerialThread::setEventCounterDone);

    connect(this, &OMVSerialThread::profileReset,
            m_port, &OMVSerialThreadWorker::profileReset);

    connect(m_port, &OMVSerialThreadWorker::profileResetDone,
            this, &OMVSerialThread::profileResetDone);

    connect(this, &OMVSerialThread::close,
            m_port, &OMVSerialThreadWorker::close);

    connect(m_port, &OMVSerialThreadWorker::closeResponse,
            this, &OMVSerialThread::closeResponse);

    // Cleanup

    connect(this, &OMVSerialThread::destroyed,
            m_port, &OMVSerialThreadWorker::deleteLater);

    connect(m_port, &OMVSerialThreadWorker::destroyed,
            m_thread, &QThread::quit);

    connect(m_thread, &QThread::finished,
            m_thread, &QThread::deleteLater);

    m_thread->start();
}

// GCOVR_EXCL_START: kills the thread outright: not something to do inside a test process
void OMVSerialThread::terminate()
{
    m_thread->terminate();
}
// GCOVR_EXCL_STOP

} // namespace session
} // namespace omv
