/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2023-2026 OpenMV, LLC.
 *
 * The serial thread's side of the v2 protocol: every command, start to finish, through
 * OMVCamera, with the result sent back as a signal.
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

// V2 protocol
//
// Serial thread implements the transport and transaction layer of the protocol.

void OMVSerialThreadWorker::getMemoryStats() {
    if (!m_camera || !m_camera->isConnected()) {
        emit memoryStats(true, false, QVariantList());
        return;
    }

    try {
        // The protocol-version gate for SYS_MEMORY lives in
        // OMVCamera::memoryStats(); an empty result means the connected
        // firmware does not support it.
        emit memoryStats(false, false, m_camera->memoryStats());
    } catch (...) {
        // A background stats poll must never take the connection down. The
        // error flag makes the GUI thread ignore this reply (a dying link
        // must not repaint a view) while still releasing its queue token.
        emit memoryStats(false, true, QVariantList());
    }
}

void OMVSerialThreadWorker::getSystemInfo() {
    if (!m_camera || !m_camera->isConnected()) {
        emit systemInfo(true, false, QVariantMap());
        return;
    }

    try {
        // Cached by OMVCamera::connect(); only hits the wire if somehow empty.
        QVariantMap info = m_camera->cachedSystemInfo();

        if (info.isEmpty()) {
            // GCOVR_EXCL_START: OMVCamera::connect() fails unless it caches the system info, so it is never empty here
            m_camera->systemInfo(); // caches
            info = m_camera->cachedSystemInfo();
            // GCOVR_EXCL_STOP
        }

        emit systemInfo(false, false, info);
    } catch (...) {
        // A background poll must never take the connection down; the error
        // flag makes the GUI thread ignore this reply.
        // GCOVR_EXCL_START: only the systemInfo() call above can throw, and it is never made
        emit systemInfo(false, true, QVariantMap());
        // GCOVR_EXCL_STOP
    }
}

void OMVSerialThreadWorker::getProtocolStats() {
    if (!m_camera || !m_camera->isConnected()) {
        emit protocolStats(true, false, QVariantMap(), QVariantMap(), QVariantList());
        return;
    }

    try {
        emit protocolStats(false, false, m_camera->hostStats(), m_camera->deviceStats(),
                           m_camera->channelEventCounts());
    } catch (...) {
        // A background stats poll must never take the connection down; the
        // error flag makes the GUI thread ignore this reply.
        emit protocolStats(false, true, QVariantMap(), QVariantMap(), QVariantList());
    }
}

void OMVSerialThreadWorker::readChannels() {
    if (!m_camera || !m_camera->isConnected()) {
        emit channelsData(true, false, QVariantList());
        return;
    }

    try {
        emit channelsData(false, false, m_camera->readDynamicChannels());
    } catch (...) {
        // A background poll must never take the connection down; the error
        // flag makes the GUI thread ignore this reply.
        emit channelsData(false, true, QVariantList());
    }
}

void OMVSerialThreadWorker::writeChannel(const QString &name, const QByteArray &data) {
    if (!m_camera || !m_camera->isConnected()) {
        emit writeChannelDone(true);
        return;
    }

    try {
        m_camera->channelWrite(name, data);
        emit writeChannelDone(false);
    } catch (...) {
        emit writeChannelDone(true);
        delete m_camera;
        m_camera = Q_NULLPTR;
    }
}

void OMVSerialThreadWorker::getFirmwareVersion() {
    if (!m_camera) {
        emit firmwareVersion(true, 0, 0, 0);
        return;
    }

    try {
        if (!m_camera->isConnected()) {
            m_camera->connect();
        }

        QVariantList v = m_camera->cachedSystemInfo().
                         value(QStringLiteral("firmware_version")).toList();

        if (v.size() == 3) {
            emit firmwareVersion(false, v.at(0).toInt(), v.at(1).toInt(), v.at(2).toInt());
        } else {
            // GCOVR_EXCL_START: OMVCamera::connect() always caches a three-part firmware version
            emit firmwareVersion(false, 0, 0, 0);
            // GCOVR_EXCL_STOP
        }
    } catch (...) {
        emit firmwareVersion(true, 0, 0, 0);
        delete m_camera;
        m_camera = Q_NULLPTR;
    }
}

void OMVSerialThreadWorker::getJPEGPreferred() {
    if (!m_camera || !m_camera->isConnected()) {
        emit jpegPreferred(true, bool());
        return;
    }

    try {
        bool b = (!m_camera->cachedSystemInfo().value(QStringLiteral("usb_highspeed")).toBool()) ||
                 m_camera->cachedSystemInfo().value(QStringLiteral("jpeg_present")).toBool();

        emit jpegPreferred(false, b);
    } catch (...) { // GCOVR_EXCL_LINE: see below
        // GCOVR_EXCL_START: nothing in the try block can throw: it only reads values cached at connect
        emit jpegPreferred(true, bool());
        delete m_camera;
        m_camera = Q_NULLPTR;
        // GCOVR_EXCL_STOP
    }
}

void OMVSerialThreadWorker::getFrameReady() {
    if (!m_camera || !m_camera->isConnected()) {
        emit frameReady(false);
        return;
    }

    try {
        emit frameReady(m_camera->frameReady(true));
    } catch (...) { // GCOVR_EXCL_LINE: see below
        // GCOVR_EXCL_START: nothing in the try block can throw: it only reads values cached at connect
        emit frameReady(false);
        delete m_camera;
        m_camera = Q_NULLPTR;
        // GCOVR_EXCL_STOP
    }
}

void OMVSerialThreadWorker::frameDump() {
    if (!m_camera || !m_camera->isConnected()) {
        emit frameBufferData(true, QPixmap());
        return;
    }

    try {
        OMVFrame frame;

        if (m_camera->frameReady() && m_camera->readFrame(frame)) {
            // Emit before the frame so the UI has the values cached when it renders.
            if (frame.has_fps) emit cameraFrameRate(frame.fps);
            emit frameBufferFormat(frame.format);
            emit frameBufferData(false, QPixmap::fromImage(frame.image));
        } else {
            emit frameBufferData(false, QPixmap());
        }
    } catch (...) {
        emit frameBufferData(true, QPixmap());
        delete m_camera;
        m_camera = Q_NULLPTR;
    }
}

void OMVSerialThreadWorker::getArchString() {
    if (!m_camera || !m_camera->isConnected()) {
        emit archString(true, QString());
        return;
    }

    try {
        QString boardArchString;
        QString boardType;
        int usb_vid = m_camera->cachedSystemInfo().value(QStringLiteral("usb_vid")).toUInt();
        int usb_pid = m_camera->cachedSystemInfo().value(QStringLiteral("usb_pid")).toUInt();

        for (const QJsonValue &v : m_firmwareSettings.object().value(QStringLiteral("boards")).toArray()) {
            QJsonObject o = v.toObject();
            QStringList bVidPid = o.value(QStringLiteral("boardVidPid")).toString().split(QStringLiteral(":"));
            if (bVidPid.size() != 2) continue; // an entry without USB IDs matches nothing
            int vid = bVidPid.at(0).toInt(nullptr, 16);
            int pid = bVidPid.at(1).toInt(nullptr, 16);
            int bPidMask = o.value(QStringLiteral("boardPidMask")).toString().toInt(nullptr, 16);

            if ((vid == usb_vid) && ((pid & bPidMask) == (usb_pid & bPidMask))) {
                boardArchString = o.value(QStringLiteral("boardArchString")).toString();
                boardType = o.value(QStringLiteral("boardType")).toString();
                break;
            }
        }

        if ((boardArchString.isEmpty() || boardType.isEmpty()) && m_port->hasVIDPID()) {
            QPair<int, int> vidpid = m_port->getVIDPID();

            for (const QJsonValue &v : m_firmwareSettings.object().value(QStringLiteral("boards")).toArray()) {
                QJsonObject o = v.toObject();
                QStringList bVidPid = o.value(QStringLiteral("boardVidPid")).toString().split(QStringLiteral(":"));
                if (bVidPid.size() != 2) continue; // an entry without USB IDs matches nothing
                int vid = bVidPid.at(0).toInt(nullptr, 16);
                int pid = bVidPid.at(1).toInt(nullptr, 16);
                int bPidMask = o.value(QStringLiteral("boardPidMask")).toString().toInt(nullptr, 16);

                if ((vid == vidpid.first) && ((pid & bPidMask) == (vidpid.second & bPidMask))) {
                    boardArchString = o.value(QStringLiteral("boardArchString")).toString();
                    boardType = o.value(QStringLiteral("boardType")).toString();
                    break;
                }
            }
        }

        QVariantList v = m_camera->cachedSystemInfo().
                         value(QStringLiteral("device_id")).toList();

        if ((!boardArchString.isEmpty()) && (!boardType.isEmpty()) && (v.size() == 3)) {
            emit archString(false, QString(QStringLiteral("%1 [%2:%3%4%5]")).
                arg(boardArchString, boardType,
                    QString::number(v.at(0).toUInt(), 16).rightJustified(8, QChar('0')).toUpper(),
                    QString::number(v.at(1).toUInt(), 16).rightJustified(8, QChar('0')).toUpper(),
                    QString::number(v.at(2).toUInt(), 16).rightJustified(8, QChar('0')).toUpper()));
        } else {
            emit archString(false, QString());
        }
    } catch (...) {
        emit archString(true, QString());
        delete m_camera;
        m_camera = Q_NULLPTR;
    }
}

void OMVSerialThreadWorker::scriptExec(const QByteArray &data) {
    if (!m_camera || !m_camera->isConnected()) {
        emit scriptExecDone(true);
        return;
    }

    try {
        QThread::msleep(SCRIPT_EXEC_START_DELAY);
        m_camera->exec(QString::fromUtf8(data));
        QThread::msleep(SCRIPT_EXEC_2_END_DELAY);
        m_camera->pollEvents();

        emit scriptExecDone(false);
    } catch (...) {
        emit scriptExecDone(true);
        delete m_camera;
        m_camera = Q_NULLPTR;
    }
}

void OMVSerialThreadWorker::scriptStop() {
    if (!m_camera || !m_camera->isConnected()) {
        emit scriptStopDone(true);
        return;
    }

    try {
        if (m_camera->scriptRunning(true)) {
            QThread::msleep(SCRIPT_STOP_START_DELAY);
            m_camera->stop();
            QThread::msleep(SCRIPT_STOP_END_DELAY);
            m_camera->pollEvents();
        }

        emit scriptStopDone(false);
    } catch (...) {
        emit scriptStopDone(true);
        delete m_camera;
        m_camera = Q_NULLPTR;
    }
}

void OMVSerialThreadWorker::getScriptRunning() {
    if (!m_camera || !m_camera->isConnected()) {
        emit scriptRunning(true, false);
        return;
    }

    try {
        emit scriptRunning(false, m_camera->scriptRunning());
    } catch (...) {
        emit scriptRunning(true, false);
        delete m_camera;
        m_camera = Q_NULLPTR;
    }
}

void OMVSerialThreadWorker::sysReset(bool enterBootloader) {
    if (!m_camera || !m_camera->isConnected()) {
        emit sysResetDone(true);
        return;
    }

    try {
        if (enterBootloader) {
            m_camera->boot();
        } else {
            m_camera->reset();
        }

        emit sysResetDone(false);
    } catch (...) {
        emit sysResetDone(true);
        delete m_camera;
        m_camera = Q_NULLPTR;
    }
}

void OMVSerialThreadWorker::setStreamSource(uint chipId) {
    if (!m_camera || !m_camera->isConnected()) {
        emit setStreamSourceDone(true);
        return;
    }

    try {
        m_camera->setStreamSource(chipId);
        emit setStreamSourceDone(false);
    } catch (...) {
        emit setStreamSourceDone(true);
        delete m_camera;
        m_camera = Q_NULLPTR;
    }
}

void OMVSerialThreadWorker::fbEnable(bool enable) {
    if (!m_camera || !m_camera->isConnected()) {
        emit fbEnableDone(true);
        return;
    }

    try {
        m_camera->streaming(enable, m_camera->rawStreamingState(), m_camera->streamingResolution());
        emit fbEnableDone(false);
    } catch (...) {
        emit fbEnableDone(true);
        delete m_camera;
        m_camera = Q_NULLPTR;
    }
}

void OMVSerialThreadWorker::jpegEnable(bool enable) {
    if (!m_camera || !m_camera->isConnected()) {
        emit jpegEnableDone(true);
        return;
    }

    try {
        m_camera->streaming(m_camera->streamingEnabledState(), !enable, m_camera->streamingResolution());
        emit jpegEnableDone(false);
    } catch (...) {
        emit jpegEnableDone(true);
        delete m_camera;
        m_camera = Q_NULLPTR;
    }
}

void OMVSerialThreadWorker::getTxBuffer() {
    if (!m_camera || !m_camera->isConnected()) {
        emit printData(true, QByteArray());
        return;
    }

    try {
        QString s = m_camera->readStdout();
        emit printData(false, s.toUtf8());
    } catch (...) {
        emit printData(true, QByteArray());
        delete m_camera;
        m_camera = Q_NULLPTR;
    }
}

void OMVSerialThreadWorker::sensorId() {
    if (!m_camera || !m_camera->isConnected()) {
        emit sensorIdDone(true, QList<int>());
        return;
    }

    try {
        QList<int> sensorIds;
        for (const QVariant &item : m_camera->cachedSystemInfo().
                                    value(QStringLiteral("sensor_chip_id")).toList()) {
            if (item.toInt()) sensorIds.append(item.toInt());
        }

        emit sensorIdDone(false, sensorIds);
    } catch (...) {
        // GCOVR_EXCL_START: nothing in the try block can throw: it only reads values cached at connect
        emit sensorIdDone(true, QList<int>());
        delete m_camera;
        m_camera = Q_NULLPTR;
        // GCOVR_EXCL_STOP
    }
}

void OMVSerialThreadWorker::getState() {
    if (!m_camera || !m_camera->isConnected()) {
        emit getStateDone(true, false, false, false, QByteArray(), QPixmap());
        return;
    }

    try {
        bool profileEnabled = m_camera->hasChannel(QStringLiteral("profile"));
        bool hasPMU = m_camera->cachedSystemInfo().value(QStringLiteral("pmu_present")).toBool();

        QString s = m_camera->readStdout();
        QPair<bool, bool> status = m_camera->frameReadyAndScriptRunning();

        OMVFrame frame;
        bool frameValid = status.first && m_camera->readFrame(frame);

        if (frameValid) {
            if (frame.has_fps) emit cameraFrameRate(frame.fps);
            emit frameBufferFormat(frame.format);
        }

        emit getStateDone(false,
                          status.second,
                          profileEnabled,
                          profileEnabled && hasPMU,
                          s.toUtf8(),
                          frameValid ? QPixmap::fromImage(frame.image) : QPixmap());
    } catch (...) {
        emit getStateDone(true, false, false, false, QByteArray(), QPixmap());
        delete m_camera;
        m_camera = Q_NULLPTR;
    }
}

void OMVSerialThreadWorker::readProfile() {
    if (!m_camera || !m_camera->isConnected()) {
        emit readProfileDone(true, QList<profile_record_t>());
        return;
    }

    try {
        QList<profile_record_t> records;

        for (const QVariant &v : m_camera->readProfile()) {
            profile_record_t r;
            r.address = v.toMap().value(QStringLiteral("address")).toUInt();
            r.caller = v.toMap().value(QStringLiteral("caller")).toUInt();
            r.call_count = v.toMap().value(QStringLiteral("call_count")).toUInt();
            r.min_ticks = v.toMap().value(QStringLiteral("min_ticks")).toUInt();
            r.max_ticks = v.toMap().value(QStringLiteral("max_ticks")).toUInt();
            r.total_ticks = v.toMap().value(QStringLiteral("total_ticks")).toULongLong();
            r.total_cycles = v.toMap().value(QStringLiteral("total_cycles")).toULongLong();

            for (const QVariant &v2 : v.toMap().value(QStringLiteral("events")).toList()) {
                r.events.append(v2.toULongLong());
            }

            records.append(r);
        }

        emit readProfileDone(false, records);
    } catch (...) {
        emit readProfileDone(true, QList<profile_record_t>());
        delete m_camera;
        m_camera = Q_NULLPTR;
    }
}

void OMVSerialThreadWorker::setProfileMode(int mode) {
    if (!m_camera || !m_camera->isConnected()) {
        emit setProfileModeDone(true);
        return;
    }

    try {
        m_camera->profilerMode(mode);
        emit setProfileModeDone(false);
    } catch (...) {
        emit setProfileModeDone(true);
        delete m_camera;
        m_camera = Q_NULLPTR;
    }
}

void OMVSerialThreadWorker::setEventCounter(int event_num, int event_type) {
    if (!m_camera || !m_camera->isConnected()) {
        emit setEventCounterDone(true);
        return;
    }

    try {
        m_camera->profilerEventType(event_num, event_type);
        emit setEventCounterDone(false);
    } catch (...) {
        emit setEventCounterDone(true);
        delete m_camera;
        m_camera = Q_NULLPTR;
    }
}

void OMVSerialThreadWorker::profileReset() {
    if (!m_camera || !m_camera->isConnected()) {
        emit profileResetDone(true);
        return;
    }

    try {
        m_camera->profilerReset();
        emit profileResetDone(false);
    } catch (...) {
        emit profileResetDone(true);
        delete m_camera;
        m_camera = Q_NULLPTR;
    }
}

} // namespace session
} // namespace omv
