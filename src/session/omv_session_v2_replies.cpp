/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2023-2026 OpenMV, LLC.
 *
 * OpenMVPluginIO's handling of the v2 results. For v2 the serial thread does each command start to
 * finish and sends back the result; these connections take it, release the command's place in the
 * queue, and pass the result on.
 */

#include "omv_session.h"
#include "omv_constants.h"

#include "omv_crc.h"
#include "omv_session_p.h"

namespace OpenMV {
namespace Internal {

void OpenMVPluginIO::connectV2Results()
{
    connect(m_port, &OpenMVPluginSerialPort::enableV2ProtocolResponse,
            this, &OpenMVPluginIO::protocolVersionDone);

    // Timeout or errored polls release their queue token but are not
    // forwarded: a dying link must not repaint the pane views.
    connect(m_port, &OpenMVPluginSerialPort::memoryStats,
            this, [this] (bool timeout, bool error, const QVariantList &entries) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_MEMORY_STATS_CPL);
                if ((!timeout) && (!error)) emit memoryStats(entries);
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OpenMVPluginSerialPort::systemInfo,
            this, [this] (bool timeout, bool error, const QVariantMap &info) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_SYSTEM_INFO_CPL);
                if ((!timeout) && (!error)) emit systemInfo(info);
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OpenMVPluginSerialPort::protocolStats,
            this, [this] (bool timeout, bool error, const QVariantMap &host,
                          const QVariantMap &device, const QVariantList &channels) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_PROTOCOL_STATS_CPL);
                if ((!timeout) && (!error)) emit protocolStats(host, device, channels);
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OpenMVPluginSerialPort::channelsData,
            this, [this] (bool timeout, bool error, const QVariantList &channels) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_READ_CHANNELS_CPL);
                if ((!timeout) && (!error)) emit channelsData(channels);
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OpenMVPluginSerialPort::writeChannelDone,
            this, [this] (bool timeout) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_WRITE_CHANNEL_CPL);
                emit writeChannelDone();
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OpenMVPluginSerialPort::firmwareVersion,
            this, [this] (bool timeout, int major, int minor, int patch) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_FIRMWARE_VERSION_CPL);
                emit firmwareVersion(major, minor, patch);
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OpenMVPluginSerialPort::jpegPreferred,
            this, [this] (bool timeout, bool preferred) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_JPEG_PREFERRED_CPL);
                emit jpegPreferred(preferred);
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OpenMVPluginSerialPort::frameBufferData,
            this, [this] (bool timeout, const QPixmap &data) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_FRAME_BUFFER_DATA_CPL);
                bool null = data.isNull();
                if (!null) emit frameBufferData(data);
                emit frameBufferEmpty(null);
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OpenMVPluginSerialPort::cameraFrameRate,
            this, [this] (double fps) { emit cameraFrameRate(fps); });

    connect(m_port, &OpenMVPluginSerialPort::frameBufferFormat,
            this, [this] (uint format) { emit frameBufferFormat(format); });

    connect(m_port, &OpenMVPluginSerialPort::setStreamSourceDone,
            this, [this] (bool timeout) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_STREAM_SOURCE_CPL);
                emit setStreamSourceDone();
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OpenMVPluginSerialPort::archString,
            this, [this] (bool timeout, const QString &arch) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_ARCH_STRING_CPL);
                emit archString(arch);
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OpenMVPluginSerialPort::scriptExecDone,
            this, [this] (bool timeout) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_SCRIPT_EXEC_CPL);
                emit scriptExecDone();
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OpenMVPluginSerialPort::scriptStopDone,
            this, [this] (bool timeout) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_SCRIPT_STOP_CPL);
                emit scriptStopDone();
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OpenMVPluginSerialPort::scriptRunning,
            this, [this] (bool timeout, bool running) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_SCRIPT_RUNNING_CPL);
                emit scriptRunning(running);
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OpenMVPluginSerialPort::sysResetDone,
            this, [this] (bool timeout) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_SYSTEM_RESET_CPL);
                emit sysResetDone();
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OpenMVPluginSerialPort::fbEnableDone,
            this, [this] (bool timeout) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_FRAME_BUFFER_ENABLE_CPL);
                emit fbEnableDone();
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OpenMVPluginSerialPort::jpegEnableDone,
            this, [this] (bool timeout) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_JPEG_ENABLE_CPL);
                emit jpegEnableDone();
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OpenMVPluginSerialPort::printData,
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

    connect(m_port, &OpenMVPluginSerialPort::sensorIdDone,
            this, [this] (bool timeout, QList<int> ids) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_SENSOR_ID_CPL);
                emit sensorIdDone(ids);
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OpenMVPluginSerialPort::getStateDone,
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

    connect(m_port, &OpenMVPluginSerialPort::readProfileDone,
            this, [this] (bool timeout, const QList<profile_record_t> &records) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_PROFILE_DATA_CPL);
                emit readProfileDone(records);
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OpenMVPluginSerialPort::setProfileModeDone,
            this, [this] (bool timeout) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_SET_PROFILE_MODE_CPL);
                emit setProfileModeDone();
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OpenMVPluginSerialPort::setEventCounterDone,
            this, [this] (bool timeout) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_SET_EVENT_COUNTER_CPL);
                emit setEventCounterDone();
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OpenMVPluginSerialPort::profileResetDone,
            this, [this] (bool timeout) {
                if (timeout) m_timeout = true;
                m_completionQueue.removeOne(V2_PROFILE_RESET_CPL);
                emit profileResetDone();
                if (m_completionQueue.isEmpty()) emit queueEmpty();
            });

    connect(m_port, &OpenMVPluginSerialPort::closeResponse,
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

} // namespace Internal
} // namespace OpenMV
