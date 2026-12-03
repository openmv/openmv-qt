/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2023-2026 OpenMV, LLC.
 *
 * OMVSession's command slots: for v2, forward to the serial thread; for v1, build the
 * command and queue it.
 */

#include "omv_session.h"
#include "omv_constants.h"

#include "omv_crc.h"
#include "omv_session_p.h"

namespace omv {
namespace session {

void OMVSession::readChannels()
{
    if (m_v2ProtocolEnabled) {
        m_completionQueue.enqueue(V2_READ_CHANNELS_CPL);
        m_port->readChannels();
        return;
    }

    // V1 protocol has no channels; an empty result means "unsupported".
    QTimer::singleShot(0, this, [this] {
        emit channelsData(QVariantList());
    });
}

void OMVSession::writeChannel(const QString &name, const QByteArray &data)
{
    if (m_v2ProtocolEnabled) {
        m_completionQueue.enqueue(V2_WRITE_CHANNEL_CPL);
        m_port->writeChannel(name, data);
        return;
    }

    // V1 protocol has no channels; complete immediately so callers waiting
    // on the callback always get it.
    QTimer::singleShot(0, this, [this] {
        emit writeChannelDone();
    });
}

void OMVSession::getFirmwareVersion()
{
    if (m_v2ProtocolEnabled) {
        m_completionQueue.enqueue(V2_FIRMWARE_VERSION_CPL);
        m_port->getFirmwareVersion();
        return;
    }

    QByteArray buffer;
    serializeByte(buffer, __USBDBG_CMD);
    serializeByte(buffer, __USBDBG_FW_VERSION);
    serializeLong(buffer, FW_VERSION_RESPONSE_LEN);
    m_postedQueue.enqueue(OMVV1Command(buffer,
                                                        FW_VERSION_RESPONSE_LEN,
                                                        FW_VERSION_START_DELAY,
                                                        FW_VERSION_END_DELAY,
                                                        true, true, true));
    m_completionQueue.enqueue(USBDBG_FW_VERSION_CPL);
    command();
}

void OMVSession::getJPEGPreferred()
{
    if (m_v2ProtocolEnabled) {
        m_completionQueue.enqueue(V2_JPEG_PREFERRED_CPL);
        m_port->getJPEGPreferred();
        return;
    }

    QTimer::singleShot(0, this, [this] {jpegPreferred(true);});
}

void OMVSession::getMemoryStats()
{
    if (m_v2ProtocolEnabled) {
        m_completionQueue.enqueue(V2_MEMORY_STATS_CPL);
        m_port->getMemoryStats();
        return;
    }

    // V1 protocol has no memory statistics; an empty result means "unsupported".
    QTimer::singleShot(0, this, [this] {
        emit memoryStats(QVariantList());
    });
}

void OMVSession::getSystemInfo()
{
    if (m_v2ProtocolEnabled) {
        m_completionQueue.enqueue(V2_SYSTEM_INFO_CPL);
        m_port->getSystemInfo();
        return;
    }

    // V1 protocol: report what the old string-based readout knew about --
    // rows for keys that are absent simply don't show.
    QTimer::singleShot(0, this, [this] {
        QVariantMap info;
        info.insert(QStringLiteral("firmware_version"),
                    QVariantList() << m_firmwareMajor << m_firmwareMinor << m_firmwarePatch);
        info.insert(QStringLiteral("protocol_version"), QVariantList() << 1 << 0 << 0);
        info.insert(QStringLiteral("usb_highspeed"), bool(m_hsOn));
        info.insert(QStringLiteral("pmu_present"), bool(m_hasPMU));
        emit systemInfo(info);
    });
}

void OMVSession::getProtocolStats()
{
    if (m_v2ProtocolEnabled) {
        m_completionQueue.enqueue(V2_PROTOCOL_STATS_CPL);
        m_port->getProtocolStats();
        return;
    }

    // V1 protocol: report the counters the old string-based readouts knew
    // about -- rows for keys that are absent simply don't show.
    QTimer::singleShot(0, this, [this] {
        QVariantMap host;
        host.insert(QStringLiteral("sent"), m_sentPackets);
        host.insert(QStringLiteral("received"), m_receivedPackets);

        QVariantMap device;
        device.insert(QStringLiteral("sent_images"), m_receivedImages);

        emit protocolStats(host, device, QVariantList());
    });
}

void OMVSession::frameSizeDump()
{
    if (m_v2ProtocolEnabled) {
        m_completionQueue.enqueue(V2_FRAME_BUFFER_DATA_CPL);
        m_port->frameDump();
        return;
    }

    QByteArray buffer;
    serializeByte(buffer, __USBDBG_CMD);
    serializeByte(buffer, __USBDBG_FRAME_SIZE);
    serializeLong(buffer, FRAME_SIZE_RESPONSE_LEN);
    m_postedQueue.enqueue(OMVV1Command(buffer,
                                                        FRAME_SIZE_RESPONSE_LEN,
                                                        FRAME_SIZE_START_DELAY,
                                                        FRAME_SIZE_END_DELAY));
    m_completionQueue.enqueue(USBDBG_FRAME_SIZE_CPL);
    command();
}

void OMVSession::getArchString()
{
    if (m_v2ProtocolEnabled) {
        m_completionQueue.enqueue(V2_ARCH_STRING_CPL);
        m_port->getArchString();
        return;
    }

    QByteArray buffer;
    serializeByte(buffer, __USBDBG_CMD);
    serializeByte(buffer, __USBDBG_ARCH_STR);
    serializeLong(buffer, ARCH_STR_RESPONSE_LEN);
    m_postedQueue.enqueue(OMVV1Command(buffer,
                                                        ARCH_STR_RESPONSE_LEN,
                                                        ARCH_STR_START_DELAY,
                                                        ARCH_STR_END_DELAY));
    m_completionQueue.enqueue(USBDBG_ARCH_STR_CPL);
    command();
}

void OMVSession::learnMTU()
{
    if (m_v2ProtocolEnabled) {
        QTimer::singleShot(0, this, [this] {learnedMTU(true);});
        return;
    }

    m_postedQueue.enqueue(OMVV1Command(QByteArray(),
                                                        sizeof(int),
                                                        LEARN_MTU_START_DELAY,
                                                        LEARN_MTU_END_DELAY));
    m_completionQueue.enqueue(USBDBG_LEARN_MTU_CPL);
    command();
}

void OMVSession::scriptExec(const QByteArray &data)
{
    if (m_v2ProtocolEnabled) {
        m_completionQueue.enqueue(V2_SCRIPT_EXEC_CPL);
        m_port->scriptExec(data);
        return;
    }

    QByteArray buffer, script = (data.size() % TABOO_PACKET_SIZE) ? data : (data + '\n');
    serializeByte(buffer, __USBDBG_CMD);
    serializeByte(buffer, __USBDBG_SCRIPT_EXEC);
    serializeLong(buffer, script.size());
    m_postedQueue.enqueue(OMVV1Command(buffer,
                                                        int(),
                                                        SCRIPT_EXEC_START_DELAY,
                                                        SCRIPT_EXEC_END_DELAY));
    m_completionQueue.enqueue(USBDBG_SCRIPT_EXEC_CPL_0);
    command();
    m_postedQueue.enqueue(OMVV1Command(script,
                                                        int(),
                                                        SCRIPT_EXEC_2_START_DELAY,
                                                        SCRIPT_EXEC_2_END_DELAY));
    m_completionQueue.enqueue(USBDBG_SCRIPT_EXEC_CPL_1);
    command();
}

void OMVSession::scriptStop()
{
    if (m_v2ProtocolEnabled) {
        m_completionQueue.enqueue(V2_SCRIPT_STOP_CPL);
        m_port->scriptStop();
        return;
    }

    QByteArray buffer;
    serializeByte(buffer, __USBDBG_CMD);
    serializeByte(buffer, __USBDBG_SCRIPT_STOP);
    serializeLong(buffer, int());
    m_postedQueue.enqueue(OMVV1Command(buffer,
                                                        int(),
                                                        SCRIPT_STOP_START_DELAY,
                                                        SCRIPT_STOP_END_DELAY));
    m_completionQueue.enqueue(USBDBG_SCRIPT_STOP_CPL);
    command();
}

void OMVSession::getScriptRunning()
{
    if (m_v2ProtocolEnabled) {
        m_completionQueue.enqueue(V2_SCRIPT_RUNNING_CPL);
        m_port->getScriptRunning();
        return;
    }

    QByteArray buffer;
    serializeByte(buffer, __USBDBG_CMD);
    serializeByte(buffer, __USBDBG_SCRIPT_RUNNING);
    serializeLong(buffer, SCRIPT_RUNNING_RESPONSE_LEN);
    m_postedQueue.enqueue(OMVV1Command(buffer,
                                                        SCRIPT_RUNNING_RESPONSE_LEN,
                                                        SCRIPT_RUNNING_START_DELAY,
                                                        SCRIPT_RUNNING_END_DELAY));
    m_completionQueue.enqueue(USBDBG_SCRIPT_RUNNING_CPL);
    command();
}

void OMVSession::templateSave(int x, int y, int w, int h, const QByteArray &path)
{
    if (m_v2ProtocolEnabled) {
        QTimer::singleShot(0, this, [this] {templateSaveDone();});
        return;
    }

    QByteArray buffer;
    serializeByte(buffer, __USBDBG_CMD);
    serializeByte(buffer, __USBDBG_TEMPLATE_SAVE);
    serializeLong(buffer, 2 + 2 + 2 + 2 + path.size());
    m_postedQueue.enqueue(OMVV1Command(buffer,
                                                        int(),
                                                        TEMPLATE_SAVE_START_DELAY,
                                                        TEMPLATE_SAVE_END_DELAY));
    m_completionQueue.enqueue(USBDBG_TEMPLATE_SAVE_CPL_0);
    command();
    buffer.clear();
    serializeWord(buffer, x);
    serializeWord(buffer, y);
    serializeWord(buffer, w);
    serializeWord(buffer, h);
    m_postedQueue.enqueue(OMVV1Command(buffer + path,
                                                        int(),
                                                        TEMPLATE_SAVE_2_START_DELAY,
                                                        TEMPLATE_SAVE_2_END_DELAY));
    m_completionQueue.enqueue(USBDBG_TEMPLATE_SAVE_CPL_1);
    command();
}

void OMVSession::descriptorSave(int x, int y, int w, int h, const QByteArray &path)
{
    if (m_v2ProtocolEnabled) {
        QTimer::singleShot(0, this, [this] {descriptorSaveDone();});
        return;
    }

    QByteArray buffer;
    serializeByte(buffer, __USBDBG_CMD);
    serializeByte(buffer, __USBDBG_DESCRIPTOR_SAVE);
    serializeLong(buffer, 2 + 2 + 2 + 2 + path.size());
    m_postedQueue.enqueue(OMVV1Command(buffer,
                                                        int(),
                                                        DESCRIPTOR_SAVE_START_DELAY,
                                                        DESCRIPTOR_SAVE_END_DELAY));
    m_completionQueue.enqueue(USBDBG_DESCRIPTOR_SAVE_CPL_0);
    command();
    buffer.clear();
    serializeWord(buffer, x);
    serializeWord(buffer, y);
    serializeWord(buffer, w);
    serializeWord(buffer, h);
    m_postedQueue.enqueue(OMVV1Command(buffer + path,
                                                        int(),
                                                        DESCRIPTOR_SAVE_2_START_DELAY,
                                                        DESCRIPTOR_SAVE_2_END_DELAY));
    m_completionQueue.enqueue(USBDBG_DESCRIPTOR_SAVE_CPL_1);
    command();
}

void OMVSession::getAttribute(int attr)
{
    if (m_v2ProtocolEnabled) {
        QTimer::singleShot(0, this, [this] {attribute(int());});
        return;
    }

    if(!m_breakUpGetAttributeCommand)
    {
        QByteArray buffer;
        serializeByte(buffer, __USBDBG_CMD);
        serializeByte(buffer, __USBDBG_ATTR_READ);
        serializeLong(buffer, ATTR_READ_RESPONSE_LEN);
        serializeWord(buffer, attr);
        m_postedQueue.enqueue(OMVV1Command(buffer,
                                                            ATTR_READ_RESPONSE_LEN,
                                                            ATTR_READ_START_DELAY,
                                                            ATTR_READ_END_DELAY));
        m_completionQueue.enqueue(USBDBG_ATTR_READ_CPL);
        command();
    }
    else
    {
        QByteArray buffer;
        serializeByte(buffer, __USBDBG_CMD);
        serializeByte(buffer, __USBDBG_ATTR_READ_2);
        serializeLong(buffer, ATTR_READ_2_PAYLOAD_LEN);
        m_postedQueue.enqueue(OMVV1Command(buffer,
                                                            int(),
                                                            ATTR_READ_0_START_DELAY,
                                                            ATTR_READ_0_END_DELAY));
        m_completionQueue.enqueue(USBDBG_ATTR_READ_CPL_0);
        command();
        buffer.clear();
        serializeLong(buffer, attr);
        m_postedQueue.enqueue(OMVV1Command(buffer,
                                                            ATTR_READ_2_REPONSE_LEN,
                                                            ATTR_READ_1_START_DELAY,
                                                            ATTR_READ_1_END_DELAY));
        m_completionQueue.enqueue(USBDBG_ATTR_READ_CPL_1);
        command();
    }
}

void OMVSession::setAttribute(int attr, int value)
{
    if (m_v2ProtocolEnabled) {
        QTimer::singleShot(0, this, [this] {setAttrributeDone();});
        return;
    }

    if(!m_breakUpSetAttributeCommand)
    {
        QByteArray buffer;
        serializeByte(buffer, __USBDBG_CMD);
        serializeByte(buffer, __USBDBG_ATTR_WRITE);
        serializeLong(buffer, int());
        serializeWord(buffer, attr);
        serializeWord(buffer, value);
        m_postedQueue.enqueue(OMVV1Command(buffer,
                                                            int(),
                                                            ATTR_WRITE_START_DELAY,
                                                            ATTR_WRITE_END_DELAY));
        m_completionQueue.enqueue(USBDBG_ATTR_WRITE_CPL);
        command();
    }
    else
    {
        QByteArray buffer;
        serializeByte(buffer, __USBDBG_CMD);
        serializeByte(buffer, __USBDBG_ATTR_WRITE);
        serializeLong(buffer, ATTR_WRITE_PAYLOAD_LEN);
        m_postedQueue.enqueue(OMVV1Command(buffer,
                                                            int(),
                                                            ATTR_WRITE_0_START_DELAY,
                                                            ATTR_WRITE_0_END_DELAY));
        m_completionQueue.enqueue(USBDBG_ATTR_WRITE_CPL_0);
        command();
        buffer.clear();
        serializeLong(buffer, attr);
        serializeLong(buffer, value);
        m_postedQueue.enqueue(OMVV1Command(buffer,
                                                            int(),
                                                            ATTR_WRITE_1_START_DELAY,
                                                            ATTR_WRITE_1_END_DELAY));
        m_completionQueue.enqueue(USBDBG_ATTR_WRITE_CPL_1);
        command();
    }
}

void OMVSession::sysReset(bool enterBootloader)
{
    if (m_v2ProtocolEnabled) {
        m_completionQueue.enqueue(V2_SYSTEM_RESET_CPL);
        m_port->sysReset(enterBootloader);
        return;
    }

    QByteArray buffer;
    serializeByte(buffer, __USBDBG_CMD);
    serializeByte(buffer, enterBootloader ? __USBDBG_SYS_RESET_TO_BL : __USBDBG_SYS_RESET);
    serializeLong(buffer, int());
    m_postedQueue.enqueue(OMVV1Command(buffer,
                                                        int(),
                                                        enterBootloader ? SYS_RESET_TO_BL_START_DELAY : SYS_RESET_START_DELAY,
                                                        enterBootloader ? SYS_RESET_TO_BL_END_DELAY : SYS_RESET_END_DELAY));
    m_completionQueue.enqueue(USBDBG_SYS_RESET_CPL);
    command();
}

void OMVSession::setStreamSource(uint chipId)
{
    if (m_v2ProtocolEnabled) {
        m_completionQueue.enqueue(V2_STREAM_SOURCE_CPL);
        m_port->setStreamSource(chipId);
        return;
    }

    // The V1 protocol has no stream-source selection; complete immediately
    // so callers waiting on the callback always get it.
    QTimer::singleShot(0, this, [this] {
        emit setStreamSourceDone();
    });
}

void OMVSession::fbEnable(bool enabled)
{
    if (m_v2ProtocolEnabled) {
        m_completionQueue.enqueue(V2_FRAME_BUFFER_ENABLE_CPL);
        m_port->fbEnable(enabled);
        return;
    }

    if(!m_breakUpFBEnable)
    {
        QByteArray buffer;
        serializeByte(buffer, __USBDBG_CMD);
        serializeByte(buffer, __USBDBG_FB_ENABLE);
        serializeLong(buffer, int());
        serializeWord(buffer, enabled ? true : false);
        m_postedQueue.enqueue(OMVV1Command(buffer,
                                                            int(),
                                                            FB_ENABLE_START_DELAY,
                                                            FB_ENABLE_END_DELAY));
        m_completionQueue.enqueue(USBDBG_FB_ENABLE_CPL);
        command();
    }
    else
    {
        QByteArray buffer;
        serializeByte(buffer, __USBDBG_CMD);
        serializeByte(buffer, __USBDBG_FB_ENABLE);
        serializeLong(buffer, FB_ENABLE_PAYLOAD_LEN);
        m_postedQueue.enqueue(OMVV1Command(buffer,
                                                            int(),
                                                            FB_ENABLE_0_START_DELAY,
                                                            FB_ENABLE_0_END_DELAY));
        m_completionQueue.enqueue(USBDBG_FB_ENABLE_CPL_0);
        command();
        buffer.clear();
        serializeLong(buffer, enabled ? true : false);
        m_postedQueue.enqueue(OMVV1Command(buffer,
                                                            int(),
                                                            FB_ENABLE_1_START_DELAY,
                                                            FB_ENABLE_1_END_DELAY));
        m_completionQueue.enqueue(USBDBG_FB_ENABLE_CPL_1);
        command();
    }
}

void OMVSession::jpegEnable(bool enabled)
{
    if (m_v2ProtocolEnabled) {
        m_completionQueue.enqueue(V2_JPEG_ENABLE_CPL);
        m_port->jpegEnable(enabled);
        return;
    }

    QTimer::singleShot(0, this, [this] {jpegEnableDone();});

//    if(!m_breakUpJPEGEnable)
//    {
//        QByteArray buffer;
//        serializeByte(buffer, __USBDBG_CMD);
//        serializeByte(buffer, __USBDBG_JPEG_ENABLE);
//        serializeLong(buffer, int());
//        serializeWord(buffer, enabled ? true : false);
//        m_postedQueue.enqueue(OMVV1Command(buffer,
//                                                            int(),
//                                                            JPEG_ENABLE_START_DELAY,
//                                                            JPEG_ENABLE_END_DELAY));
//        m_completionQueue.enqueue(USBDBG_JPEG_ENABLE_CPL);
//        command();
//    }
//    else
//    {
//        QByteArray buffer;
//        serializeByte(buffer, __USBDBG_CMD);
//        serializeByte(buffer, __USBDBG_JPEG_ENABLE);
//        serializeLong(buffer, JPEG_ENABLE_PAYLOAD_LEN);
//        m_postedQueue.enqueue(OMVV1Command(buffer,
//                                                            int(),
//                                                            JPEG_ENABLE_0_START_DELAY,
//                                                            JPEG_ENABLE_0_END_DELAY));
//        m_completionQueue.enqueue(USBDBG_JPEG_ENABLE_CPL_0);
//        command();
//        buffer.clear();
//        serializeLong(buffer, enabled ? true : false);
//        m_postedQueue.enqueue(OMVV1Command(buffer,
//                                                            int(),
//                                                            JPEG_ENABLE_1_START_DELAY,
//                                                            JPEG_ENABLE_1_END_DELAY));
//        m_completionQueue.enqueue(USBDBG_JPEG_ENABLE_CPL_1);
//        command();
//    }
}

void OMVSession::getTxBuffer()
{
    if (m_v2ProtocolEnabled) {
        m_completionQueue.enqueue(V2_PRINT_DATA_CPL);
        m_port->getTxBuffer();
        return;
    }

    QByteArray buffer;
    serializeByte(buffer, __USBDBG_CMD);
    serializeByte(buffer, __USBDBG_TX_BUF_LEN);
    serializeLong(buffer, TX_BUF_LEN_RESPONSE_LEN);
    m_postedQueue.enqueue(OMVV1Command(buffer,
                                                        TX_BUF_LEN_RESPONSE_LEN,
                                                        TX_BUF_LEN_START_DELAY,
                                                        TX_BUF_LEN_END_DELAY));
    m_completionQueue.enqueue(USBDBG_TX_BUF_LEN_CPL);
    command();
}

void OMVSession::sensorId()
{
    if (m_v2ProtocolEnabled) {
        m_completionQueue.enqueue(V2_SENSOR_ID_CPL);
        m_port->sensorId();
        return;
    }

    QByteArray buffer;
    serializeByte(buffer, __USBDBG_CMD);
    serializeByte(buffer, __USBDBG_SENSOR_ID);
    serializeLong(buffer, SENSOR_ID_RESPONSE_LEN);
    m_postedQueue.enqueue(OMVV1Command(buffer,
                                                        SENSOR_ID_RESPONSE_LEN,
                                                        SENSOR_ID_START_DELAY,
                                                        SENSOR_ID_END_DELAY));
    m_completionQueue.enqueue(USBDBG_SENSOR_ID_CPL);
    command();
}

void OMVSession::mainTerminalInput(const QByteArray &data)
{
    if (m_v2ProtocolEnabled) {
        return;
    }

    if(m_mainTerminalInput)
    {
        QByteArray buffer, text = (data.size() % TABOO_PACKET_SIZE) ? data : (data + '\0');
        serializeByte(buffer, __USBDBG_CMD);
        serializeByte(buffer, __USBDBG_TX_INPUT);
        serializeLong(buffer, text.size());
        m_postedQueue.enqueue(OMVV1Command(buffer,
                                                            int(),
                                                            TX_INPUT_0_START_DELAY,
                                                            TX_INPUT_0_END_DELAY));
        m_completionQueue.enqueue(USBDBG_TX_INPUT_CPL_0);
        command();
        m_postedQueue.enqueue(OMVV1Command(text,
                                                            int(),
                                                            TX_INPUT_1_START_DELAY,
                                                            TX_INPUT_1_END_DELAY));
        m_completionQueue.enqueue(USBDBG_TX_INPUT_CPL_1);
        command();
    }
}

void OMVSession::timeInput()
{
    if (m_v2ProtocolEnabled) {
        return;
    }

    QDateTime dt = QDateTime::currentDateTime();
    QByteArray rtcTuple;
    serializeLong(rtcTuple, dt.date().year());
    serializeLong(rtcTuple, dt.date().month());
    serializeLong(rtcTuple, dt.date().day());
    serializeLong(rtcTuple, dt.date().dayOfWeek());
    serializeLong(rtcTuple, dt.time().hour());
    serializeLong(rtcTuple, dt.time().minute());
    serializeLong(rtcTuple, dt.time().second());
    serializeLong(rtcTuple, dt.time().msec());
    QByteArray buffer;
    serializeByte(buffer, __USBDBG_CMD);
    serializeByte(buffer, __USBDBG_TIME_INPUT);
    serializeLong(buffer, rtcTuple.size());
    m_postedQueue.enqueue(OMVV1Command(buffer,
                                                        int(),
                                                        TIME_INPUT_0_START_DELAY,
                                                        TIME_INPUT_0_END_DELAY));
    m_completionQueue.enqueue(USBDBG_TIME_INPUT_CPL_0);
    command();
    m_postedQueue.enqueue(OMVV1Command(rtcTuple,
                                                        int(),
                                                        TIME_INPUT_1_START_DELAY,
                                                        TIME_INPUT_1_END_DELAY));
    m_completionQueue.enqueue(USBDBG_TIME_INPUT_CPL_1);
    command();
}

void OMVSession::getState()
{
    if (m_v2ProtocolEnabled) {
        m_completionQueue.enqueue(V2_GET_STATE_CPL);
        m_port->getState();
        return;
    }

    int payload_len = m_getStateVariableSize
        ? (m_hsOn ? GET_STATE_PAYLOAD_LEN_HS : GET_STATE_PAYLOAD_LEN_FS)
        : GET_STATE_PAYLOAD_LEN;
    QByteArray buffer;
    serializeByte(buffer, __USBDBG_CMD);
    serializeByte(buffer, __USBDBG_GET_STATE);
    serializeLong(buffer, payload_len);
    m_postedQueue.enqueue(OMVV1Command(buffer,
                                                        payload_len,
                                                        GET_STATE_START_DELAY,
                                                        GET_STATE_END_DELAY));
    m_completionQueue.enqueue(USBDBG_GET_STATE_CPL);
    command();
}

void OMVSession::readProfile()
{
    if (m_v2ProtocolEnabled) {
        m_completionQueue.enqueue(V2_PROFILE_DATA_CPL);
        m_port->readProfile();
        return;
    }

    QByteArray buffer;
    serializeByte(buffer, __USBDBG_CMD);
    serializeByte(buffer, __USBDBG_PROFILE_SIZE);
    serializeLong(buffer, PROFILE_SIZE_RESPONSE_LEN);
    m_postedQueue.enqueue(OMVV1Command(buffer,
                                                        PROFILE_SIZE_RESPONSE_LEN,
                                                        PROFILE_SIZE_START_DELAY,
                                                        PROFILE_SIZE_END_DELAY));
    m_completionQueue.enqueue(USBDBG_PROFILE_SIZE_CPL);
    command();
}

void OMVSession::setProfileMode(int mode)
{
    if (m_v2ProtocolEnabled) {
        m_completionQueue.enqueue(V2_SET_PROFILE_MODE_CPL);
        m_port->setProfileMode(mode);
        return;
    }

    QByteArray buffer;
    serializeByte(buffer, __USBDBG_CMD);
    serializeByte(buffer, __USBDBG_SET_PROFILE_MODE);
    serializeLong(buffer, SET_PROFILE_MODE_PAYLOAD_LEN);
    m_postedQueue.enqueue(OMVV1Command(buffer,
                                                        int(),
                                                        SET_PROFILE_MODE_0_START_DELAY,
                                                        SET_PROFILE_MODE_0_END_DELAY));
    m_completionQueue.enqueue(USBDBG_SET_PROFILE_MODE_0_CPL);
    command();
    buffer.clear();
    serializeLong(buffer, mode);
    m_postedQueue.enqueue(OMVV1Command(buffer,
                                                        int(),
                                                        SET_PROFILE_MODE_1_START_DELAY,
                                                        SET_PROFILE_MODE_1_END_DELAY));
    m_completionQueue.enqueue(USBDBG_SET_PROFILE_MODE_1_CPL);
    command();
}

void OMVSession::setEventCounter(int event_num, int event_type)
{
    if (m_v2ProtocolEnabled) {
        m_completionQueue.enqueue(V2_SET_EVENT_COUNTER_CPL);
        m_port->setEventCounter(event_num, event_type);
        return;
    }

    QByteArray buffer;
    serializeByte(buffer, __USBDBG_CMD);
    serializeByte(buffer, __USBDBG_SET_EVT_CNTR);
    serializeLong(buffer, SET_EVENT_COUNTER_PAYLOAD_LEN);
    m_postedQueue.enqueue(OMVV1Command(buffer,
                                                        int(),
                                                        SET_EVT_CNTR_0_START_DELAY,
                                                        SET_EVT_CNTR_0_END_DELAY));
    m_completionQueue.enqueue(USBDBG_SET_EVT_CNTR_0_CPL);
    command();
    buffer.clear();
    serializeLong(buffer, event_num);
    serializeLong(buffer, event_type);
    m_postedQueue.enqueue(OMVV1Command(buffer,
                                                        int(),
                                                        SET_EVT_CNTR_1_START_DELAY,
                                                        SET_EVT_CNTR_1_END_DELAY));
    m_completionQueue.enqueue(USBDBG_SET_EVT_CNTR_1_CPL);
    command();
}

void OMVSession::profileReset()
{
    if (m_v2ProtocolEnabled) {
        m_completionQueue.enqueue(V2_PROFILE_RESET_CPL);
        m_port->profileReset();
        return;
    }

    QByteArray buffer;
    serializeByte(buffer, __USBDBG_CMD);
    serializeByte(buffer, __USBDBG_PROFILE_RESET);
    serializeLong(buffer, PROFILE_RESET_PAYLOAD_LEN);
    m_postedQueue.enqueue(OMVV1Command(buffer,
                                                        int(),
                                                        PROFILE_RESET_START_DELAY,
                                                        PROFILE_RESET_END_DELAY));
    m_completionQueue.enqueue(USBDBG_PROFILE_RESET_CPL);
    command();
}

} // namespace session
} // namespace omv
