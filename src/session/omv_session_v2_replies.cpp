/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2023-2026 OpenMV, LLC.
 *
 * OMVSession's handling of the v2 results. For v2 the serial thread does each command start to
 * finish and sends back the result; these connections take it, release the command's place in the
 * queue, and pass the result on.
 */

#include "omv_session.h"
#include "omv_constants.h"

#include "omv_crc.h"
#include "omv_session_p.h"

namespace omv {
namespace session {

void OMVSession::connectV2Results()
{
    connect(m_port, &OMVSerialThread::enableV2ProtocolResponse,
            this, &OMVSession::protocolVersionDone);

    // Timeout or errored polls release their queue token but are not
    // forwarded: a dying link must not repaint the pane views.
    connect(m_port, &OMVSerialThread::memoryStats,
            this, [this] (bool timeout, bool error, const QVariantList &entries) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_MEMORY_STATS_CPL);
                if ((!timeout) && (!error)) emit memoryStats(entries);
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OMVSerialThread::systemInfo,
            this, [this] (bool timeout, bool error, const QVariantMap &info) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_SYSTEM_INFO_CPL);
                if ((!timeout) && (!error)) emit systemInfo(info);
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OMVSerialThread::protocolStats,
            this, [this] (bool timeout, bool error, const QVariantMap &host,
                          const QVariantMap &device, const QVariantList &channels) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_PROTOCOL_STATS_CPL);
                if ((!timeout) && (!error)) emit protocolStats(host, device, channels);
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OMVSerialThread::channelsData,
            this, [this] (bool timeout, bool error, const QVariantList &channels) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_READ_CHANNELS_CPL);
                if ((!timeout) && (!error)) emit channelsData(channels);
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OMVSerialThread::writeChannelDone,
            this, [this] (bool timeout) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_WRITE_CHANNEL_CPL);
                emit writeChannelDone();
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OMVSerialThread::firmwareVersion,
            this, [this] (bool timeout, int major, int minor, int patch) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_FIRMWARE_VERSION_CPL);
                emit firmwareVersion(major, minor, patch);
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OMVSerialThread::jpegPreferred,
            this, [this] (bool timeout, bool preferred) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_JPEG_PREFERRED_CPL);
                emit jpegPreferred(preferred);
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OMVSerialThread::frameBufferData,
            this, [this] (bool timeout, const QPixmap &data) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_FRAME_BUFFER_DATA_CPL);
                bool null = data.isNull();
                if (!null) emit frameBufferData(data);
                emit frameBufferEmpty(null);
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OMVSerialThread::cameraFrameRate,
            this, [this] (double fps) { emit cameraFrameRate(fps); });

    connect(m_port, &OMVSerialThread::frameBufferFormat,
            this, [this] (uint format) { emit frameBufferFormat(format); });

    connect(m_port, &OMVSerialThread::setStreamSourceDone,
            this, [this] (bool timeout) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_STREAM_SOURCE_CPL);
                emit setStreamSourceDone();
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OMVSerialThread::archString,
            this, [this] (bool timeout, const QString &arch) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_ARCH_STRING_CPL);
                emit archString(arch);
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OMVSerialThread::scriptExecDone,
            this, [this] (bool timeout) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_SCRIPT_EXEC_CPL);
                emit scriptExecDone();
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OMVSerialThread::scriptStopDone,
            this, [this] (bool timeout) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_SCRIPT_STOP_CPL);
                emit scriptStopDone();
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OMVSerialThread::scriptRunning,
            this, [this] (bool timeout, bool running) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_SCRIPT_RUNNING_CPL);
                emit scriptRunning(running);
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OMVSerialThread::sysResetDone,
            this, [this] (bool timeout) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_SYSTEM_RESET_CPL);
                emit sysResetDone();
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OMVSerialThread::fbEnableDone,
            this, [this] (bool timeout) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_FRAME_BUFFER_ENABLE_CPL);
                emit fbEnableDone();
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OMVSerialThread::jpegEnableDone,
            this, [this] (bool timeout) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_JPEG_ENABLE_CPL);
                emit jpegEnableDone();
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OMVSerialThread::printData,
            this, [this] (bool timeout, const QByteArray &data) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_PRINT_DATA_CPL);

                if (data.size()) {
                    m_lineBuffer.append(QByteArray(data).append('\0').split(0).takeFirst());
                    doTxBufCpl();
                } else if (m_lineBuffer.size()) {
                    emit printData(pasrsePrintData(m_lineBuffer));
                    m_lineBuffer.clear();
                    emit printEmpty(true);
                } else {
                    emit printEmpty(true);
                }

                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OMVSerialThread::sensorIdDone,
            this, [this] (bool timeout, QList<int> ids) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_SENSOR_ID_CPL);
                emit sensorIdDone(ids);
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OMVSerialThread::getStateDone,
            this, [this] (bool timeout, bool running, bool profileEnabled, bool hasPMU,
                          const QByteArray &data, const QPixmap &img) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_GET_STATE_CPL);
                emit scriptRunning(running);

                if (data.size()) {
                    m_lineBuffer.append(QByteArray(data).append('\0').split(0).takeFirst());
                    doTxBufCpl();
                } else if (m_lineBuffer.size()) {
                    emit printData(pasrsePrintData(m_lineBuffer));
                    m_lineBuffer.clear();
                    emit printEmpty(true);
                } else {
                    emit printEmpty(true);
                }

                bool null = img.isNull();
                if (!null) emit frameBufferData(img);
                emit frameBufferEmpty(null);

                m_profileEnabled = profileEnabled;
                m_hasPMU = hasPMU;

                emit getStateDone();
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OMVSerialThread::readProfileDone,
            this, [this] (bool timeout, const QList<profile_record_t> &records) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_PROFILE_DATA_CPL);
                emit readProfileDone(records);
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OMVSerialThread::setProfileModeDone,
            this, [this] (bool timeout) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_SET_PROFILE_MODE_CPL);
                emit setProfileModeDone();
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OMVSerialThread::setEventCounterDone,
            this, [this] (bool timeout) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_SET_EVENT_COUNTER_CPL);
                emit setEventCounterDone();
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OMVSerialThread::profileResetDone,
            this, [this] (bool timeout) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_PROFILE_RESET_CPL);
                emit profileResetDone();
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OMVSerialThread::closeResponse,
            this, [this] (bool timeout) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_CLOSE_CPL);

                if (m_lineBuffer.size()) {
                    emit printData(pasrsePrintData(m_lineBuffer));
                    m_lineBuffer.clear();
                }

                m_v2ProtocolEnabled = false;

                emit closeResponse();
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });
}

} // namespace session
} // namespace omv
