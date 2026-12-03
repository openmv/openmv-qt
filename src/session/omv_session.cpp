/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2023-2026 OpenMV, LLC.
 *
 * OpenMVPluginIO: the camera API the application calls. Commands go in as slots and results
 * come back as signals, over either protocol.
 * 
 * For the old (v1) protocol this object is the transaction layer: each slot builds its
 * command and queues it with a completion code, the serial thread carries it, and
 * commandResult() handles the reply by its code. For v2 each slot forwards to the serial
 * thread, which does the whole command, and the completion code only orders the results.
 * 
 * The queue, the reply handling and protocol detection are here. The command slots are in
 * omv_session_commands.cpp and the v1 bootloader's in v1/omv_v1_session_bootloader.cpp.
 */

#include "omv_session.h"
#include "omv_constants.h"

#include "omv_crc.h"
#include "omv_session_p.h"

namespace OpenMV {
namespace Internal {

OpenMVPluginIO::OpenMVPluginIO(OpenMVPluginSerialPort *port, QObject *parent) : QObject(parent)
{
    m_port = port;

    connect(m_port, &OpenMVPluginSerialPort::commandResult,
            this, &OpenMVPluginIO::commandResult);

    m_postedQueue = QQueue<OpenMVPluginSerialPortCommand>();
    m_completionQueue = QQueue<int>();
    m_frameSizeW = int();
    m_frameSizeH = int();
    m_frameSizeBPP = int();
    m_record_count = int();
    m_record_size = int();
    m_event_count = int();
    m_mtu = MTU_DEFAULT_SIZE;
    m_pixelBuffer = QByteArray();
    m_lineBuffer = QByteArray();
    m_timeout = bool();
    m_breakUpGetAttributeCommand = bool();
    m_breakUpSetAttributeCommand = bool();
    m_breakUpFBEnable = bool();
    m_breakUpJPEGEnable = bool();
    m_rgb565ByteReversed = bool();
    m_newPixformat = bool();
    m_mainTerminalInput = bool();
    m_bootloaderHS = bool();
    m_bootloaderFastMode = bool();
    m_hsOn = bool();
    m_getStateVariableSize = bool();
    m_profileEnabled = bool();
    m_hasPMU = bool();
    m_archString = QString();
    m_firmwareMajor = int();
    m_firmwareMinor = int();
    m_firmwarePatch = int();
    m_sensorID = uint();
    m_sentPackets = uint();
    m_receivedPackets = uint();
    m_receivedImages = uint();

    //////////////
    // V2 protocol
    //////////////

    m_v2ProtocolEnabled = bool();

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

void OpenMVPluginIO::command()
{
    if((!m_postedQueue.isEmpty())
    && (!m_completionQueue.isEmpty())
    && (m_postedQueue.size() == m_completionQueue.size()))
    {
        m_port->command(m_postedQueue.dequeue());
        m_sentPackets++;
    }
}

void OpenMVPluginIO::doFrameSizeCpl(int w, int h, int bpp)
{
    if((0 < w) && (w < 32768) && (0 < h) && (h < 32768) && (0 <= bpp) && (bpp <= (1024 * 1024 * 1024)))
    {
        int size = getImageSize(w, h, bpp, m_newPixformat, PIXFORMAT_JPEG); // Works for PNG too.

        // If we dump a multiple of the bulk packet size (64/512 bytes) this results in a ZLP
        // packet being sent from TinyUSB... Which messes up our synchronization with the camera
        // as we will issue the next command before the ZLP has been received.
        if (!(size % (m_hsOn ? HS_EP_SIZE : FS_EP_SIZE)))
        {
            size += 1; // Add 1 extra byte to ensure we don't have ZLP packet issues.
        }

        if(size)
        {
            for(int i = 0, j = (size + m_mtu - 1) / m_mtu; i < j; i++)
            {
                int new_size = qMin(size - ((j - 1 - i) * m_mtu), m_mtu);
                QByteArray buffer;
                serializeByte(buffer, __USBDBG_CMD);
                serializeByte(buffer, __USBDBG_FRAME_DUMP);
                serializeLong(buffer, new_size);
                m_postedQueue.push_front(OpenMVPluginSerialPortCommand(buffer, new_size, FRAME_DUMP_START_DELAY, FRAME_DUMP_END_DELAY, true, true));
                m_completionQueue.insert(1, USBDBG_FRAME_DUMP_CPL);
            }

            m_frameSizeW = w;
            m_frameSizeH = h;
            m_frameSizeBPP = bpp;
        }
        else
        {
            emit frameBufferEmpty(true);
        }
    }
    else
    {
        emit frameBufferEmpty(true);
    }
}

void OpenMVPluginIO::doTxBufCpl()
{
    QByteArrayList list = m_lineBuffer.split('\n');
    m_lineBuffer = list.takeLast();

    QByteArray out;

    for(int i = 0, j = list.size(); i < j; i++)
    {
        out.append(pasrsePrintData(list.at(i) + '\n'));
    }

    if(!out.isEmpty())
    {
        emit printData(out);
    }

    emit printEmpty(m_lineBuffer.isEmpty());
}

void OpenMVPluginIO::commandResult(const OpenMVPluginSerialPortCommandResult &commandResult)
{
    if(Q_LIKELY(!m_completionQueue.isEmpty()))
    {
        if(commandResult.m_ok)
        {
            QByteArray data = commandResult.m_data;
            m_receivedPackets++;

            switch(m_completionQueue.head())
            {
                case CHECK_PROTOCOL_VERSION_CPL:
                {
                    // V1 Protocol response will be 0/1.
                    // V2 Protocol response will be the proto sync.
                    m_v2ProtocolEnabled = deserializeWord(data) == OMVProto::SYNC_WORD;
                    m_port->enableV2Protocol(m_v2ProtocolEnabled);
                    break;
                }
                case CHECK_PROTOCOL_VERSION_CPL_SPLIT:
                {
                    if(data.size())
                    {
                        // V1 Protocol response will be 0/1.
                        // V2 Protocol response will be the proto sync.
                        m_v2ProtocolEnabled = deserializeWord(data) == OMVProto::SYNC_WORD;
                        m_port->enableV2Protocol(m_v2ProtocolEnabled);
                    }

                    break;
                }
                case USBDBG_FW_VERSION_CPL:
                {
                    // The optimizer will mess up the order if executed in emit.
                    m_firmwareMajor = deserializeLong(data);
                    m_firmwareMinor = deserializeLong(data);
                    m_firmwarePatch = deserializeLong(data);
                    emit firmwareVersion(m_firmwareMajor, m_firmwareMinor, m_firmwarePatch);
                    break;
                }
                case USBDBG_FRAME_SIZE_CPL:
                {
                    // The optimizer will mess up the order if executed in doFrameSizeCpl.
                    int w = deserializeLong(data);
                    int h = deserializeLong(data);
                    int bpp = deserializeLong(data);
                    doFrameSizeCpl(w, h, bpp);
                    break;
                }
                case USBDBG_FRAME_DUMP_CPL:
                {
                    m_pixelBuffer.append(data);

                    int size = getImageSize(m_frameSizeW, m_frameSizeH, m_frameSizeBPP, m_newPixformat, PIXFORMAT_JPEG);

                    if(m_pixelBuffer.size() >= size) // Works for PNG too.
                    {
                        m_pixelBuffer.chop(m_pixelBuffer.size() - size);

                        QPixmap pixmap = getImageFromData(m_pixelBuffer, m_frameSizeW, m_frameSizeH, m_frameSizeBPP, m_rgb565ByteReversed, m_newPixformat, PIXFORMAT_JPEG); // Works for PNG too.
                        bool null = pixmap.isNull();

                        if(!null)
                        {
                            emit frameBufferData(pixmap);
                            m_receivedImages++;
                        }

                        m_frameSizeW = int();
                        m_frameSizeH = int();
                        m_frameSizeBPP = int();
                        m_pixelBuffer.clear();
                        emit frameBufferEmpty(null);
                    }
                    // DISABLED - NOT REQUIRED - FIXING ZLP OVERLAP WAS WHY THINGS STALL - REMOVE AFTER TRIAL PERIOD
                    //
                    // else
                    // {
                    //     QByteArray buffer;
                    //     serializeByte(buffer, __USBDBG_CMD);
                    //     serializeByte(buffer, __USBDBG_FRAME_DUMP);
                    //     serializeLong(buffer, FRAME_DUMP_UNLOCK_RESPONSE_LEN);
                    //     m_postedQueue.push_front(OpenMVPluginSerialPortCommand(buffer, FRAME_DUMP_UNLOCK_RESPONSE_LEN, FRAME_DUMP_UNLOCK_START_DELAY, FRAME_DUMP_UNLOCK_END_DELAY));
                    //     m_completionQueue.insert(1, USBDBG_FRAME_DUMP_UNLOCK_CPL);
                    // }
                    //
                    // DISABLED - NOT REQUIRED - FIXING ZLP OVERLAP WAS WHY THINGS STALL - REMOVE AFTER TRIAL PERIOD
                    else
                    {
                        m_frameSizeW = int();
                        m_frameSizeH = int();
                        m_frameSizeBPP = int();
                        m_pixelBuffer.clear();
                        emit frameBufferEmpty(true);
                    }

                    break;
                }
                case USBDBG_FRAME_DUMP_UNLOCK_CPL:
                {
                    m_frameSizeW = int();
                    m_frameSizeH = int();
                    m_frameSizeBPP = int();
                    m_pixelBuffer.clear();
                    emit frameBufferEmpty(true);
                    break;
                }
                case USBDBG_ARCH_STR_CPL:
                {
                    m_archString = QString::fromUtf8(data.append('\0').split(0).takeFirst());
                    emit archString(m_archString);
                    break;
                }
                case USBDBG_LEARN_MTU_CPL:
                {
                    m_mtu = deserializeLong(data);
                    emit learnedMTU(true);
                    break;
                }
                case USBDBG_SCRIPT_EXEC_CPL_0:
                {
                    break;
                }
                case USBDBG_SCRIPT_EXEC_CPL_1:
                {
                    emit scriptExecDone();
                    break;
                }
                case USBDBG_SCRIPT_STOP_CPL:
                {
                    emit scriptStopDone();
                    break;
                }
                case USBDBG_SCRIPT_RUNNING_CPL:
                {
                    emit scriptRunning(deserializeLong(data));
                    break;
                }
                case USBDBG_TEMPLATE_SAVE_CPL_0:
                {
                    break;
                }
                case USBDBG_TEMPLATE_SAVE_CPL_1:
                {
                    emit templateSaveDone();
                    break;
                }
                case USBDBG_DESCRIPTOR_SAVE_CPL_0:
                {
                    break;
                }
                case USBDBG_DESCRIPTOR_SAVE_CPL_1:
                {
                    emit descriptorSaveDone();
                    break;
                }
                case USBDBG_ATTR_READ_CPL:
                {
                    emit attribute(deserializeByte(data));
                    break;
                }
                case USBDBG_ATTR_READ_CPL_0:
                {
                    break;
                }
                case USBDBG_ATTR_READ_CPL_1:
                {
                    emit attribute(deserializeByte(data));
                    break;
                }
                case USBDBG_ATTR_WRITE_CPL_0:
                {
                    break;
                }
                case USBDBG_ATTR_WRITE_CPL_1:
                {
                    emit setAttrributeDone();
                    break;
                }
                case USBDBG_ATTR_WRITE_CPL:
                {
                    emit setAttrributeDone();
                    break;
                }
                case USBDBG_SYS_RESET_CPL:
                {
                    emit sysResetDone();
                    break;
                }
                case USBDBG_FB_ENABLE_CPL:
                {
                    emit fbEnableDone();
                    break;
                }
                case USBDBG_FB_ENABLE_CPL_0:
                {
                    break;
                }
                case USBDBG_FB_ENABLE_CPL_1:
                {
                    emit fbEnableDone();
                    break;
                }
                case USBDBG_JPEG_ENABLE_CPL:
                {
                    emit jpegEnableDone();
                    break;
                }
                case USBDBG_JPEG_ENABLE_CPL_0:
                {
                    break;
                }
                case USBDBG_JPEG_ENABLE_CPL_1:
                {
                    emit jpegEnableDone();
                    break;
                }
                case USBDBG_TX_BUF_LEN_CPL:
                {
                    int len = deserializeLong(data);

                    if(len)
                    {
                        // If we dump a multiple of the bulk packet size (64/512 bytes) this results in a ZLP
                        // packet being sent from TinyUSB... Which messes up our synchronization with the camera
                        // as we will issue the next command before the ZLP has been received.
                        if (!(len % (m_hsOn ? HS_EP_SIZE : FS_EP_SIZE)))
                        {
                            len -= 1; // Remove 1 byte to ensure we don't have ZLP packet issues.
                        }

                        for(int i = 0, j = (len + m_mtu - 1) / m_mtu; i < j; i++)
                        {
                            int new_len = qMin(len - ((j - 1 - i) * m_mtu), m_mtu);
                            QByteArray buffer;
                            serializeByte(buffer, __USBDBG_CMD);
                            serializeByte(buffer, __USBDBG_TX_BUF);
                            serializeLong(buffer, new_len);
                            m_postedQueue.push_front(OpenMVPluginSerialPortCommand(buffer, new_len, TX_BUF_START_DELAY, TX_BUF_END_DELAY, true, true));
                            m_completionQueue.insert(1, USBDBG_TX_BUF_CPL);
                        }
                    }
                    else if(m_lineBuffer.size())
                    {
                        emit printData(pasrsePrintData(m_lineBuffer));
                        m_lineBuffer.clear();
                        emit printEmpty(true);
                    }
                    else
                    {
                        emit printEmpty(true);
                    }

                    break;
                }
                case USBDBG_TX_BUF_CPL:
                {
                    m_lineBuffer.append(data);
                    doTxBufCpl();
                    break;
                }
                case USBDBG_SENSOR_ID_CPL:
                {
                    m_sensorID = deserializeLong(data);
                    emit sensorIdDone(QList<int>() << m_sensorID);
                    break;
                }
                case USBDBG_TX_INPUT_CPL_0:
                {
                    break;
                }
                case USBDBG_TX_INPUT_CPL_1:
                {
                    break;
                }
                case USBDBG_TIME_INPUT_CPL_0:
                {
                    break;
                }
                case USBDBG_TIME_INPUT_CPL_1:
                {
                    break;
                }
                case USBDBG_GET_STATE_CPL:
                {
                    int payload_len = m_getStateVariableSize ? (m_hsOn ? GET_STATE_PAYLOAD_LEN_HS : GET_STATE_PAYLOAD_LEN_FS) : GET_STATE_PAYLOAD_LEN;

                    if (data.size() == payload_len)
                    {
                        int flags = deserializeLong(data);
                        int w = deserializeLong(data);
                        int h = deserializeLong(data);
                        int bpp = deserializeLong(data);

                        emit scriptRunning(flags & __USBDBG_GET_STATE_FLAGS_SCRIPT);

                        if(flags & __USBDBG_GET_STATE_FLAGS_TEXT)
                        {
                            m_lineBuffer.append(data.append('\0').split(0).takeFirst());
                            doTxBufCpl();
                        }
                        else if(m_lineBuffer.size())
                        {
                            emit printData(pasrsePrintData(m_lineBuffer));
                            m_lineBuffer.clear();
                            emit printEmpty(true);
                        }
                        else
                        {
                            emit printEmpty(true);
                        }

                        if(flags & __USBDBG_GET_STATE_FLAGS_FRAME)
                        {
                            doFrameSizeCpl(w, h, bpp);
                        }
                        else
                        {
                            emit frameBufferEmpty(true);
                        }

                        m_profileEnabled = !!(flags & __USBDBG_GET_STATE_FLAGS_PROFILE);
                        m_hasPMU = m_profileEnabled && (flags & __USBDBG_GET_STATE_FLAGS_HAS_PMU);
                    }
                    else if(m_lineBuffer.size())
                    {
                        emit printData(pasrsePrintData(m_lineBuffer));
                        m_lineBuffer.clear();
                    }

                    emit getStateDone();

                    break;
                }
                case USBDBG_PROFILE_SIZE_CPL:
                {
                    m_record_count = deserializeLong(data);
                    m_record_size = deserializeLong(data);
                    m_event_count = deserializeLong(data);

                    if(m_record_count)
                    {
                        // If we dump a multiple of the bulk packet size (64/512 bytes) this results in a ZLP
                        // packet being sent from TinyUSB... Which messes up our synchronization with the camera
                        // as we will issue the next command before the ZLP has been received.
                        if (!((m_record_count * m_record_size) % (m_hsOn ? HS_EP_SIZE : FS_EP_SIZE)))
                        {
                            m_record_count--; // Drop the last record to ensure we don't have ZLP packet issues.
                        }
                    }

                    if(m_record_count)
                    {
                        QByteArray buffer;
                        serializeByte(buffer, __USBDBG_CMD);
                        serializeByte(buffer, __USBDBG_PROFILE_DUMP);
                        serializeLong(buffer, m_record_count * m_record_size);
                        m_postedQueue.push_front(OpenMVPluginSerialPortCommand(buffer, m_record_count * m_record_size, PROFILE_DUMP_START_DELAY, PROFILE_DUMP_END_DELAY, true, true));
                        m_completionQueue.insert(1, USBDBG_PROFILE_DUMP_CPL);
                    }
                    else
                    {
                        m_record_count = int();
                        m_record_size = int();
                        m_event_count = int();
                        QList<profile_record_t> records;
                        emit readProfileDone(records);
                    }

                    break;
                }
                case USBDBG_PROFILE_DUMP_CPL:
                {
                    typedef struct __attribute__((packed)) profile_record_raw {
                        uint32_t address;
                        uint32_t caller;
                        uint32_t call_count;
                        uint32_t min_ticks;
                        uint32_t max_ticks;
                        uint64_t total_ticks;
                        uint64_t total_cycles;
                        uint64_t events[];
                        // uint32_t spacing
                    } profile_record_raw_t;

                    QList<profile_record_t> records;

                    int raw_record_size = sizeof(profile_record_raw_t) + (m_event_count * sizeof(uint64_t)) + sizeof(uint32_t);
                    int max_valid_record_count = data.size() / raw_record_size;

                    for (int i = 0; i < max_valid_record_count; i++)
                    {
                        profile_record_raw_t *raw = (profile_record_raw_t *) (data.data() + (i * raw_record_size));
                        profile_record_t record;

                        record.address = raw->address;
                        record.caller = raw->caller;
                        record.call_count = raw->call_count;
                        record.min_ticks = raw->min_ticks;
                        record.max_ticks = raw->max_ticks;
                        record.total_ticks = raw->total_ticks;
                        record.total_cycles = raw->total_cycles;

                        for (int j = 0; j < m_event_count; j++)
                        {
                            record.events.append(raw->events[j]);
                        }

                        records.append(record);
                    }

                    m_record_count = int();
                    m_record_size = int();
                    m_event_count = int();
                    emit readProfileDone(records);
                    break;
                }
                case USBDBG_SET_PROFILE_MODE_0_CPL:
                {
                    break;
                }
                case USBDBG_SET_PROFILE_MODE_1_CPL:
                {
                    emit setProfileModeDone();
                    break;
                }
                case USBDBG_SET_EVT_CNTR_0_CPL:
                {
                    break;
                }
                case USBDBG_SET_EVT_CNTR_1_CPL:
                {
                    emit setEventCounterDone();
                    break;
                }
                case USBDBG_PROFILE_RESET_CPL:
                {
                    emit profileResetDone();
                    break;
                }
                case BOOTLDR_START_CPL:
                {
                    int result = deserializeLong(data);
                    emit gotBootloaderStart((result == V1_BOOTLDR) || (result == V2_BOOTLDR) || (result == V3_BOOTLDR), result);
                    break;
                }
                case BOOTLDR_RESET_CPL:
                {
                    emit bootloaderResetDone(true);
                    break;
                }
                case BOOTLDR_ERASE_CPL:
                {
                    emit flashEraseDone(true);
                    break;
                }
                case BOOTLDR_WRITE_CPL:
                {
                    emit flashWriteDone(true);
                    break;
                }
                case BOOTLDR_QUERY_CPL:
                {
                    // The optimizer will mess up the order if executed in emit.
                    int all_start = deserializeLong(data);
                    int start = deserializeLong(data);
                    int last = deserializeLong(data);
                    emit bootloaderQueryDone(all_start, start, last);
                    break;
                }
                case BOOTLDR_QSPIF_ERASE_CPL:
                {
                    emit bootloaderQSPIFEraseDone(true);
                    break;
                }
                case BOOTLDR_QSPIF_WRITE_CPL:
                {
                    emit bootloaderQSPIFWriteDone(true);
                    break;
                }
                case BOOTLDR_QSPIF_LAYOUT_CPL:
                {
                    // The optimizer will mess up the order if executed in emit.
                    int start_block = deserializeLong(data);
                    int max_block = deserializeLong(data);
                    int block_size_in_bytes = deserializeLong(data);
                    emit bootloaderQSPIFLayoutDone(start_block, max_block, block_size_in_bytes);
                    break;
                }
                case BOOTLDR_QSPIF_MEMTEST_CPL:
                {
                    bool result = deserializeLong(data);
                    emit bootloaderQSPIFMemtestDone(result);
                    break;
                }
                case CLOSE_CPL:
                {
                    if(m_lineBuffer.size())
                    {
                        emit printData(pasrsePrintData(m_lineBuffer));
                        m_lineBuffer.clear();
                    }

                    m_v2ProtocolEnabled = false;
                    m_profileEnabled = false;
                    m_hasPMU = false;
                    m_archString = QString();
                    m_firmwareMajor = int();
                    m_firmwareMinor = int();
                    m_firmwarePatch = int();
                    m_sensorID = uint();
                    m_sentPackets = uint();
                    m_receivedPackets = uint();
                    m_receivedImages = uint();
                    emit closeResponse();
                    break;
                }
            }

            m_completionQueue.dequeue();

            if (m_postedQueue.isEmpty() && m_completionQueue.isEmpty())
            {
                emit queueEmpty();
            }

            command();
        }
        else
        {
            forever
            {
                switch(m_completionQueue.head())
                {
                    case CHECK_PROTOCOL_VERSION_CPL:
                    {
                        m_v2ProtocolEnabled = false;
                        m_port->enableV2Protocol(m_v2ProtocolEnabled);
                        break;
                    }
                    case CHECK_PROTOCOL_VERSION_CPL_SPLIT:
                    {
                        m_v2ProtocolEnabled = false;
                        m_port->enableV2Protocol(m_v2ProtocolEnabled);
                        break;
                    }
                    case USBDBG_FW_VERSION_CPL:
                    {
                        emit firmwareVersion(int(), int(), int());
                        break;
                    }
                    case USBDBG_FRAME_SIZE_CPL:
                    {
                        emit frameBufferEmpty(true);
                        break;
                    }
                    case USBDBG_FRAME_DUMP_CPL:
                    {
                        m_frameSizeW = int();
                        m_frameSizeH = int();
                        m_frameSizeBPP = int();
                        m_pixelBuffer.clear();
                        emit frameBufferEmpty(true);
                        break;
                    }
                    case USBDBG_FRAME_DUMP_UNLOCK_CPL:
                    {
                        m_frameSizeW = int();
                        m_frameSizeH = int();
                        m_frameSizeBPP = int();
                        m_pixelBuffer.clear();
                        emit frameBufferEmpty(true);
                        break;
                    }
                    case USBDBG_ARCH_STR_CPL:
                    {
                        emit archString(QString());
                        break;
                    }
                    case USBDBG_LEARN_MTU_CPL:
                    {
                        m_mtu = MTU_DEFAULT_SIZE;
                        emit learnedMTU(false);
                        break;
                    }
                    case USBDBG_SCRIPT_EXEC_CPL_0:
                    {
                        break;
                    }
                    case USBDBG_SCRIPT_EXEC_CPL_1:
                    {
                        emit scriptExecDone();
                        break;
                    }
                    case USBDBG_SCRIPT_STOP_CPL:
                    {
                        emit scriptStopDone();
                        break;
                    }
                    case USBDBG_SCRIPT_RUNNING_CPL:
                    {
                        emit scriptRunning(bool());
                        break;
                    }
                    case USBDBG_TEMPLATE_SAVE_CPL_0:
                    {
                        break;
                    }
                    case USBDBG_TEMPLATE_SAVE_CPL_1:
                    {
                        emit templateSaveDone();
                        break;
                    }
                    case USBDBG_DESCRIPTOR_SAVE_CPL_0:
                    {
                        break;
                    }
                    case USBDBG_DESCRIPTOR_SAVE_CPL_1:
                    {
                        emit descriptorSaveDone();
                        break;
                    }
                    case USBDBG_ATTR_READ_CPL:
                    {
                        emit attribute(int());
                        break;
                    }
                    case USBDBG_ATTR_READ_CPL_0:
                    {
                        break;
                    }
                    case USBDBG_ATTR_READ_CPL_1:
                    {
                        emit attribute(int());
                        break;
                    }
                    case USBDBG_ATTR_WRITE_CPL:
                    {
                        emit setAttrributeDone();
                        break;
                    }
                    case USBDBG_ATTR_WRITE_CPL_0:
                    {
                        break;
                    }
                    case USBDBG_ATTR_WRITE_CPL_1:
                    {
                        emit setAttrributeDone();
                        break;
                    }
                    case USBDBG_SYS_RESET_CPL:
                    {
                        emit sysResetDone();
                        break;
                    }
                    case USBDBG_FB_ENABLE_CPL:
                    {
                        emit fbEnableDone();
                        break;
                    }
                    case USBDBG_FB_ENABLE_CPL_0:
                    {
                        break;
                    }
                    case USBDBG_FB_ENABLE_CPL_1:
                    {
                        emit fbEnableDone();
                        break;
                    }
                    case USBDBG_JPEG_ENABLE_CPL:
                    {
                        emit jpegEnableDone();
                        break;
                    }
                    case USBDBG_JPEG_ENABLE_CPL_0:
                    {
                        break;
                    }
                    case USBDBG_JPEG_ENABLE_CPL_1:
                    {
                        emit jpegEnableDone();
                        break;
                    }
                    case USBDBG_TX_BUF_LEN_CPL:
                    {
                        if(m_lineBuffer.size())
                        {
                            emit printData(pasrsePrintData(m_lineBuffer));
                            m_lineBuffer.clear();
                        }

                        emit printEmpty(true);

                        break;
                    }
                    case USBDBG_TX_BUF_CPL:
                    {
                        if(m_lineBuffer.size())
                        {
                            emit printData(pasrsePrintData(m_lineBuffer));
                            m_lineBuffer.clear();
                        }

                        emit printEmpty(true);

                        break;
                    }
                    case USBDBG_SENSOR_ID_CPL:
                    {
                        emit sensorIdDone(QList<int>() << int());
                        break;
                    }
                    case USBDBG_TX_INPUT_CPL_0:
                    {
                        break;
                    }
                    case USBDBG_TX_INPUT_CPL_1:
                    {
                        break;
                    }
                    case USBDBG_TIME_INPUT_CPL_0:
                    {
                        break;
                    }
                    case USBDBG_TIME_INPUT_CPL_1:
                    {
                        break;
                    }
                    case USBDBG_GET_STATE_CPL:
                    {
                        emit scriptRunning(bool());

                        emit frameBufferEmpty(true);

                        if(m_lineBuffer.size())
                        {
                            emit printData(pasrsePrintData(m_lineBuffer));
                            m_lineBuffer.clear();
                        }

                        emit printEmpty(true);

                        emit getStateDone();

                        break;
                    }
                    case USBDBG_PROFILE_SIZE_CPL:
                    {
                        QList<profile_record_t> records;
                        emit readProfileDone(records);
                        break;
                    }
                    case USBDBG_PROFILE_DUMP_CPL:
                    {
                        m_record_count = int();
                        m_record_size = int();
                        m_event_count = int();
                        QList<profile_record_t> records;
                        emit readProfileDone(records);
                        break;
                    }
                    case USBDBG_SET_PROFILE_MODE_0_CPL:
                    {
                        break;
                    }
                    case USBDBG_SET_PROFILE_MODE_1_CPL:
                    {
                        emit setProfileModeDone();
                        break;
                    }
                    case USBDBG_SET_EVT_CNTR_0_CPL:
                    {
                        break;
                    }
                    case USBDBG_SET_EVT_CNTR_1_CPL:
                    {
                        emit setEventCounterDone();
                        break;
                    }
                    case USBDBG_PROFILE_RESET_CPL:
                    {
                        emit profileResetDone();
                        break;
                    }
                    case BOOTLDR_START_CPL:
                    {
                        emit gotBootloaderStart(false, int());
                        break;
                    }
                    case BOOTLDR_RESET_CPL:
                    {
                        emit bootloaderResetDone(false);
                        break;
                    }
                    case BOOTLDR_ERASE_CPL:
                    {
                        emit flashEraseDone(false);
                        break;
                    }
                    case BOOTLDR_WRITE_CPL:
                    {
                        emit flashWriteDone(false);
                        break;
                    }
                    case BOOTLDR_QUERY_CPL:
                    {
                        emit bootloaderQueryDone(int(), int(), int());
                        break;
                    }
                    case BOOTLDR_QSPIF_ERASE_CPL:
                    {
                        emit bootloaderQSPIFEraseDone(false);
                        break;
                    }
                    case BOOTLDR_QSPIF_WRITE_CPL:
                    {
                        emit bootloaderQSPIFWriteDone(false);
                        break;
                    }
                    case BOOTLDR_QSPIF_LAYOUT_CPL:
                    {
                        emit bootloaderQSPIFLayoutDone(int(), int(), int());
                        break;
                    }
                    case BOOTLDR_QSPIF_MEMTEST_CPL:
                    {
                        emit bootloaderQSPIFMemtestDone(false);
                        break;
                    }
                    case CLOSE_CPL:
                    {
                        if(m_lineBuffer.size())
                        {
                            emit printData(pasrsePrintData(m_lineBuffer));
                            m_lineBuffer.clear();
                        }

                        m_v2ProtocolEnabled = false;
                        m_profileEnabled = false;
                        m_hasPMU = false;
                        m_archString = QString();
                        m_firmwareMajor = int();
                        m_firmwareMinor = int();
                        m_firmwarePatch = int();
                        m_sensorID = uint();
                        m_sentPackets = uint();
                        m_receivedPackets = uint();
                        m_receivedImages = uint();
                        emit closeResponse();
                        break;
                    }
                }

                m_completionQueue.dequeue();

                if (m_postedQueue.isEmpty() && m_completionQueue.isEmpty())
                {
                    emit queueEmpty();
                }

                if((!m_postedQueue.isEmpty())
                && (!m_completionQueue.isEmpty())
                && (m_postedQueue.size() == m_completionQueue.size()))
                {
                    m_postedQueue.dequeue();
                }
                else
                {
                    break;
                }
            }

            m_timeout = true;
        }
    }
}

bool OpenMVPluginIO::getTimeout()
{
    bool timeout = m_timeout;
    m_timeout = false;
    return timeout;
}

bool OpenMVPluginIO::queueisEmpty() const
{
    return m_postedQueue.isEmpty() && m_completionQueue.isEmpty();
}

bool OpenMVPluginIO::frameSizeDumpQueued() const
{
    return m_completionQueue.contains(USBDBG_FRAME_SIZE_CPL) ||
           m_completionQueue.contains(USBDBG_FRAME_DUMP_CPL) ||
           m_completionQueue.contains(USBDBG_FRAME_DUMP_UNLOCK_CPL) ||
           m_completionQueue.contains(V2_FRAME_BUFFER_DATA_CPL);
}

bool OpenMVPluginIO::getScriptRunningQueued() const
{
    return m_completionQueue.contains(USBDBG_SCRIPT_RUNNING_CPL) ||
           m_completionQueue.contains(V2_SCRIPT_RUNNING_CPL);
}

bool OpenMVPluginIO::getAttributeQueued() const
{
    return m_completionQueue.contains(USBDBG_ATTR_READ_CPL);
}

bool OpenMVPluginIO::getTxBufferQueued() const
{
    return m_completionQueue.contains(USBDBG_TX_BUF_LEN_CPL) ||
           m_completionQueue.contains(USBDBG_TX_BUF_CPL) ||
           m_completionQueue.contains(V2_PRINT_DATA_CPL);
}

bool OpenMVPluginIO::getStateQueued() const
{
    return m_completionQueue.contains(USBDBG_GET_STATE_CPL) ||
           m_completionQueue.contains(USBDBG_FRAME_DUMP_CPL) ||
           m_completionQueue.contains(USBDBG_FRAME_DUMP_UNLOCK_CPL) ||
           m_completionQueue.contains(V2_GET_STATE_CPL);
}

bool OpenMVPluginIO::readProfileQueued() const
{
    return m_completionQueue.contains(USBDBG_PROFILE_SIZE_CPL) ||
           m_completionQueue.contains(USBDBG_PROFILE_DUMP_CPL) ||
           m_completionQueue.contains(V2_PROFILE_DATA_CPL);
}

bool OpenMVPluginIO::getMemoryStatsQueued() const
{
    return m_completionQueue.contains(V2_MEMORY_STATS_CPL);
}

bool OpenMVPluginIO::getSystemInfoQueued() const
{
    return m_completionQueue.contains(V2_SYSTEM_INFO_CPL);
}

bool OpenMVPluginIO::getProtocolStatsQueued() const
{
    return m_completionQueue.contains(V2_PROTOCOL_STATS_CPL);
}

bool OpenMVPluginIO::readChannelsQueued() const
{
    return m_completionQueue.contains(V2_READ_CHANNELS_CPL);
}

void OpenMVPluginIO::checkProtocolVerison(bool splitCommand)
{
    // STM32 USBDBG Behavior:
    // * Entire USB transfer (up to 64 bytes) is treated as one command.
    // * Command at the start of the packet is read (first byte checked), remaining bytes ignored.
    // -> Will respond with firmware version (extra bytes ignored).

    // TinyUSB USBDBG Behavior:
    // * 6-bytes read at a time, first byte checked if valid, and remaining bytes used as part of command.
    // -> Will respond with firmware version (extra bytes read, but ignored as invalid commands).

    // V2 Behavior:
    // * Sync pattern checked for 1 byte at a time.
    // * Valid packet after sync is processed.
    // -> Ignores leading USBDBG command and processes valid V2 command.

    // Solution (in one USB packet):
    // * USBDBG command with read response (6-bytes).
    // * V2 Packet with sync header (18-bytes) (multiple of 6-bytes for TinyUSB USBDBG).

    const int USBDBG_LEN = 6;
    const int V2_LEN = 4;

    QByteArray buffer;

    // First part - 6 byte packet with a read response.
    serializeByte(buffer, __USBDBG_CMD);
    serializeByte(buffer, __USBDBG_SCRIPT_RUNNING);
    serializeLong(buffer, SCRIPT_RUNNING_RESPONSE_LEN);

    // Second part - 18 byte V2 packet.
    serializeWord(buffer, OMVProto::SYNC_WORD);
    serializeByte(buffer, 0);
    serializeByte(buffer, 0);
    serializeByte(buffer, 0);
    serializeByte(buffer, OMVPOpcode::PROTO_SYNC);
    serializeWord(buffer, V2_LEN);
    serializeWord(buffer, crc16(buffer.mid(USBDBG_LEN, OMVProto::HEADER_SIZE - 2)));
    buffer.append(QByteArray(V2_LEN, 0));
    serializeLong(buffer, crc32(buffer.mid(USBDBG_LEN + OMVProto::HEADER_SIZE, V2_LEN)));

    // Sanity check for USBDBG.
    Q_ASSERT(!(buffer.size() % USBDBG_LEN));

    for (int i = USBDBG_LEN; i < buffer.size(); i += USBDBG_LEN) {
        Q_ASSERT(buffer.at(i) != __USBDBG_CMD);
    }

    // On Mac for the RT1062 and AE3, they cannot handle receiving all 4 commands at once.
    // Splitting the command up into UDSBG_LEN sized commands seems to work around this...
    //
    // Note that you cannot send the split packet first for STM32 USBDBG as it will crash them...
    int len = SCRIPT_RUNNING_RESPONSE_LEN;

    if (splitCommand) {
        for (int i = 0, ii = buffer.size(); i < ii; i += USBDBG_LEN) {
            QByteArray part = buffer.left(USBDBG_LEN);
            buffer = buffer.mid(USBDBG_LEN);
            m_postedQueue.enqueue(OpenMVPluginSerialPortCommand(part,
                                                                (i == (ii - USBDBG_LEN)) ? len : 0,
                                                                SCRIPT_RUNNING_START_DELAY,
                                                                SCRIPT_RUNNING_END_DELAY,
                                                                true, false, i == 0, true));
            m_completionQueue.enqueue(CHECK_PROTOCOL_VERSION_CPL_SPLIT);
        }
    }
    else
    {
        m_postedQueue.enqueue(OpenMVPluginSerialPortCommand(buffer,
                                                            len,
                                                            SCRIPT_RUNNING_START_DELAY,
                                                            SCRIPT_RUNNING_END_DELAY,
                                                            true, false, len > 0, true));
        m_completionQueue.enqueue(CHECK_PROTOCOL_VERSION_CPL);
    }

    command();
}

void OpenMVPluginIO::forceV2Protocol()
{
    // For a network link the protocol is known to be V2, so skip checkProtocolVerison()'s
    // detection probe entirely -- on a lossy link that probe's 5s no-resend read_timeout stalls
    // the connect. This sets the same state the probe's response handler would (see above): the
    // V2 flag here, and the port's V2 mode via enableV2Protocol(). No response to wait for.
    m_v2ProtocolEnabled = true;
    m_port->enableV2Protocol(true);
}

void OpenMVPluginIO::close()
{
    if (m_v2ProtocolEnabled) {
        m_completionQueue.enqueue(V2_CLOSE_CPL);
        m_port->close();
        return;
    }

    m_postedQueue.enqueue(OpenMVPluginSerialPortCommand(QByteArray(),
                                                        int(),
                                                        int(),
                                                        int()));
    m_completionQueue.enqueue(CLOSE_CPL);
    command();
}

QByteArray OpenMVPluginIO::pasrsePrintData(const QByteArray &data)
{
    enum
    {
        ASCII,
        UTF_8,
        EXIT_0,
        EXIT_1
    }
    int_stateMachine = ASCII;
    bool strip_newline = false;

    QByteArray int_shiftReg = QByteArray();
    QByteArray int_frameBufferData = QByteArray();

    QByteArray buffer;

    for(int i = 0, j = data.size(); i < j; i++)
    {
        if((int_stateMachine == UTF_8) && ((data.at(i) & 0xC0) != 0x80))
        {
            int_stateMachine = ASCII;
        }

        if((int_stateMachine == EXIT_0) && ((data.at(i) & 0xFF) != 0x00))
        {
            int_stateMachine = ASCII;
        }

        switch(int_stateMachine)
        {
            case ASCII:
            {
                if(((data.at(i) & 0xE0) == 0xC0)
                || ((data.at(i) & 0xF0) == 0xE0)
                || ((data.at(i) & 0xF8) == 0xF0)
                || ((data.at(i) & 0xFC) == 0xF8)
                || ((data.at(i) & 0xFE) == 0xFC)) // UTF_8
                {
                    int_shiftReg.clear();

                    int_stateMachine = UTF_8;
                }
                else if((data.at(i) & 0xFF) == 0xFF)
                {
                    int_stateMachine = EXIT_0;
                }
                else if((data.at(i) & 0xC0) == 0x80)
                {
                    int_frameBufferData.append(data.at(i));
                }
                else if((data.at(i) & 0xFF) == 0xFE)
                {
                    int size = int_frameBufferData.size();
                    QByteArray temp;

                    for(int k = 0, l = (size / 4) * 4; k < l; k += 4)
                    {
                        int x = 0;
                        x |= (int_frameBufferData.at(k + 0) & 0x3F) << 0;
                        x |= (int_frameBufferData.at(k + 1) & 0x3F) << 6;
                        x |= (int_frameBufferData.at(k + 2) & 0x3F) << 12;
                        x |= (int_frameBufferData.at(k + 3) & 0x3F) << 18;
                        temp.append((x >> 0) & 0xFF);
                        temp.append((x >> 8) & 0xFF);
                        temp.append((x >> 16) & 0xFF);
                    }

                    if((size % 4) == 3) // 2 bytes -> 16-bits -> 24-bits sent
                    {
                        int x = 0;
                        x |= (int_frameBufferData.at(size - 3) & 0x3F) << 0;
                        x |= (int_frameBufferData.at(size - 2) & 0x3F) << 6;
                        x |= (int_frameBufferData.at(size - 1) & 0x0F) << 12;
                        temp.append((x >> 0) & 0xFF);
                        temp.append((x >> 8) & 0xFF);
                    }

                    if((size % 4) == 2) // 1 byte -> 8-bits -> 16-bits sent
                    {
                        int x = 0;
                        x |= (int_frameBufferData.at(size - 2) & 0x3F) << 0;
                        x |= (int_frameBufferData.at(size - 1) & 0x03) << 6;
                        temp.append((x >> 0) & 0xFF);
                    }

                    QPixmap pixmap = QPixmap::fromImage(QImage::fromData(temp));

                    if(!pixmap.isNull())
                    {
                        emit frameBufferData(pixmap);
                    }

                    int_frameBufferData.clear();

                    strip_newline = true;
                }
                else if((data.at(i) & 0x80) == 0x00) // ASCII
                {
                    if(strip_newline)
                    {
                        if(data.at(i) == '\r') break;
                        strip_newline = false;
                        if(data.at(i) == '\n') break;
                    }

                    buffer.append(data.at(i));
                }

                break;
            }

            case UTF_8:
            {
                if((((int_shiftReg.at(0) & 0xE0) == 0xC0) && (int_shiftReg.size() == 1))
                || (((int_shiftReg.at(0) & 0xF0) == 0xE0) && (int_shiftReg.size() == 2))
                || (((int_shiftReg.at(0) & 0xF8) == 0xF0) && (int_shiftReg.size() == 3))
                || (((int_shiftReg.at(0) & 0xFC) == 0xF8) && (int_shiftReg.size() == 4))
                || (((int_shiftReg.at(0) & 0xFE) == 0xFC) && (int_shiftReg.size() == 5)))
                {
                    buffer.append(int_shiftReg + data.at(i));

                    int_stateMachine = ASCII;
                }

                break;
            }

            case EXIT_0:
            {
                int_stateMachine = EXIT_1;

                break;
            }

            case EXIT_1:
            {
                int_stateMachine = ASCII;

                break;
            }
        }

        int_shiftReg = int_shiftReg.append(data.at(i)).right(5);
    }

    return buffer;
}

} // namespace Internal
} // namespace OpenMV
