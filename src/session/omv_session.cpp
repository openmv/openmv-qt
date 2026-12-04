/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2023-2026 OpenMV, LLC.
 *
 * OMVSession: the camera API the application calls. Commands go in as slots and results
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

namespace omv {
namespace session {

OMVSession::OMVSession(OMVSerialThread *port, QObject *parent) : QObject(parent)
{
    m_port = port;

    connect(m_port, &OMVSerialThread::commandResult,
            this, &OMVSession::commandResult);

    m_postedQueue = QQueue<OMVV1Command>();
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

    connectV2Results();
}

void OMVSession::command()
{
    if((!m_postedQueue.isEmpty())
    && (!m_completionQueue.isEmpty())
    && (m_postedQueue.size() == m_completionQueue.size()))
    {
        m_port->command(m_postedQueue.dequeue());
        m_sentPackets++;
    }
}

void OMVSession::doFrameSizeCpl(int w, int h, int bpp)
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
                m_postedQueue.push_front(OMVV1Command(buffer, new_size, FRAME_DUMP_START_DELAY, FRAME_DUMP_END_DELAY, true, true));
                m_completionQueue.insert(1, USBDBG_FRAME_DUMP_CPL);
            }

            m_frameSizeW = w;
            m_frameSizeH = h;
            m_frameSizeBPP = bpp;
        }
        else
        {
            // GCOVR_EXCL_START: size is never 0 here: 0 is a multiple of the packet size, so it got the extra byte above
            emit frameBufferEmpty(true);
            // GCOVR_EXCL_STOP
        }
    }
    else
    {
        emit frameBufferEmpty(true);
    }
}

void OMVSession::doTxBufCpl()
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

void OMVSession::commandResult(const OMVV1CommandResult &commandResult)
{
    if(Q_LIKELY(!m_completionQueue.isEmpty()))
    {
        if(commandResult.m_ok)
        {
            commandSucceeded(commandResult);
        }
        else
        {
            commandTimedOut();
        }
    }
}

// A command's reply arrived: handle it by the completion code at the head of the queue, then
// send the next command.
void OMVSession::commandSucceeded(const OMVV1CommandResult &commandResult)
{
    QByteArray data = commandResult.m_data;
    m_receivedPackets++;

    switch(m_completionQueue.head())
    {
        case CHECK_PROTOCOL_VERSION_CPL:
        {
            doCheckProtocolVersionCpl(data);
            break;
        }
        case CHECK_PROTOCOL_VERSION_CPL_SPLIT:
        {
            doCheckProtocolVersionCplSplit(data);
            break;
        }
        case USBDBG_FW_VERSION_CPL:
        {
            doUsbdbgFwVersionCpl(data);
            break;
        }
        case USBDBG_FRAME_SIZE_CPL:
        {
            doUsbdbgFrameSizeCpl(data);
            break;
        }
        case USBDBG_FRAME_DUMP_CPL:
        {
            doUsbdbgFrameDumpCpl(data);
            break;
        }
        // GCOVR_EXCL_START: the frame dump's unlock step is commented out (see doUsbdbgFrameDumpCpl): nothing queues this
        case USBDBG_FRAME_DUMP_UNLOCK_CPL:
        {
            doUsbdbgFrameDumpUnlockCpl();
            break;
        }
        // GCOVR_EXCL_STOP
        case USBDBG_ARCH_STR_CPL:
        {
            doUsbdbgArchStrCpl(data);
            break;
        }
        case USBDBG_LEARN_MTU_CPL:
        {
            doUsbdbgLearnMtuCpl(data);
            break;
        }
        case USBDBG_SCRIPT_EXEC_CPL_0:
        {
            doUsbdbgScriptExecCpl0();
            break;
        }
        case USBDBG_SCRIPT_EXEC_CPL_1:
        {
            doUsbdbgScriptExecCpl1();
            break;
        }
        case USBDBG_SCRIPT_STOP_CPL:
        {
            doUsbdbgScriptStopCpl();
            break;
        }
        case USBDBG_SCRIPT_RUNNING_CPL:
        {
            doUsbdbgScriptRunningCpl(data);
            break;
        }
        case USBDBG_TEMPLATE_SAVE_CPL_0:
        {
            doUsbdbgTemplateSaveCpl0();
            break;
        }
        case USBDBG_TEMPLATE_SAVE_CPL_1:
        {
            doUsbdbgTemplateSaveCpl1();
            break;
        }
        case USBDBG_DESCRIPTOR_SAVE_CPL_0:
        {
            doUsbdbgDescriptorSaveCpl0();
            break;
        }
        case USBDBG_DESCRIPTOR_SAVE_CPL_1:
        {
            doUsbdbgDescriptorSaveCpl1();
            break;
        }
        case USBDBG_ATTR_READ_CPL:
        {
            doUsbdbgAttrReadCpl(data);
            break;
        }
        case USBDBG_ATTR_READ_CPL_0:
        {
            doUsbdbgAttrReadCpl0();
            break;
        }
        case USBDBG_ATTR_READ_CPL_1:
        {
            doUsbdbgAttrReadCpl1(data);
            break;
        }
        case USBDBG_ATTR_WRITE_CPL_0:
        {
            doUsbdbgAttrWriteCpl0();
            break;
        }
        case USBDBG_ATTR_WRITE_CPL_1:
        {
            doUsbdbgAttrWriteCpl1();
            break;
        }
        case USBDBG_ATTR_WRITE_CPL:
        {
            doUsbdbgAttrWriteCpl();
            break;
        }
        case USBDBG_SYS_RESET_CPL:
        {
            doUsbdbgSysResetCpl();
            break;
        }
        case USBDBG_FB_ENABLE_CPL:
        {
            doUsbdbgFbEnableCpl();
            break;
        }
        case USBDBG_FB_ENABLE_CPL_0:
        {
            doUsbdbgFbEnableCpl0();
            break;
        }
        case USBDBG_FB_ENABLE_CPL_1:
        {
            doUsbdbgFbEnableCpl1();
            break;
        }
        // GCOVR_EXCL_START: v1 jpegEnable() is commented out (see omv_session_commands.cpp): nothing queues this
        case USBDBG_JPEG_ENABLE_CPL:
        {
            doUsbdbgJpegEnableCpl();
            break;
        }
        case USBDBG_JPEG_ENABLE_CPL_0:
        {
            doUsbdbgJpegEnableCpl0();
            break;
        }
        case USBDBG_JPEG_ENABLE_CPL_1:
        {
            doUsbdbgJpegEnableCpl1();
            break;
        }
        // GCOVR_EXCL_STOP
        case USBDBG_TX_BUF_LEN_CPL:
        {
            doUsbdbgTxBufLenCpl(data);
            break;
        }
        case USBDBG_TX_BUF_CPL:
        {
            doUsbdbgTxBufCpl(data);
            break;
        }
        case USBDBG_SENSOR_ID_CPL:
        {
            doUsbdbgSensorIdCpl(data);
            break;
        }
        case USBDBG_TX_INPUT_CPL_0:
        {
            doUsbdbgTxInputCpl0();
            break;
        }
        case USBDBG_TX_INPUT_CPL_1:
        {
            doUsbdbgTxInputCpl1();
            break;
        }
        case USBDBG_TIME_INPUT_CPL_0:
        {
            doUsbdbgTimeInputCpl0();
            break;
        }
        case USBDBG_TIME_INPUT_CPL_1:
        {
            doUsbdbgTimeInputCpl1();
            break;
        }
        case USBDBG_GET_STATE_CPL:
        {
            doUsbdbgGetStateCpl(data);
            break;
        }
        case USBDBG_PROFILE_SIZE_CPL:
        {
            doUsbdbgProfileSizeCpl(data);
            break;
        }
        case USBDBG_PROFILE_DUMP_CPL:
        {
            doUsbdbgProfileDumpCpl(data);
            break;
        }
        case USBDBG_SET_PROFILE_MODE_0_CPL:
        {
            doUsbdbgSetProfileMode0Cpl();
            break;
        }
        case USBDBG_SET_PROFILE_MODE_1_CPL:
        {
            doUsbdbgSetProfileMode1Cpl();
            break;
        }
        case USBDBG_SET_EVT_CNTR_0_CPL:
        {
            doUsbdbgSetEvtCntr0Cpl();
            break;
        }
        case USBDBG_SET_EVT_CNTR_1_CPL:
        {
            doUsbdbgSetEvtCntr1Cpl();
            break;
        }
        case USBDBG_PROFILE_RESET_CPL:
        {
            doUsbdbgProfileResetCpl();
            break;
        }
        case BOOTLDR_START_CPL:
        {
            doBootldrStartCpl(data);
            break;
        }
        case BOOTLDR_RESET_CPL:
        {
            doBootldrResetCpl();
            break;
        }
        case BOOTLDR_ERASE_CPL:
        {
            doBootldrEraseCpl();
            break;
        }
        case BOOTLDR_WRITE_CPL:
        {
            doBootldrWriteCpl();
            break;
        }
        case BOOTLDR_QUERY_CPL:
        {
            doBootldrQueryCpl(data);
            break;
        }
        case BOOTLDR_QSPIF_ERASE_CPL:
        {
            doBootldrQspifEraseCpl();
            break;
        }
        case BOOTLDR_QSPIF_WRITE_CPL:
        {
            doBootldrQspifWriteCpl();
            break;
        }
        case BOOTLDR_QSPIF_LAYOUT_CPL:
        {
            doBootldrQspifLayoutCpl(data);
            break;
        }
        case BOOTLDR_QSPIF_MEMTEST_CPL:
        {
            doBootldrQspifMemtestCpl(data);
            break;
        }
        case CLOSE_CPL:
        {
            doCloseCpl();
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

void OMVSession::doCheckProtocolVersionCpl(QByteArray &data)
{
    // V1 Protocol response will be 0/1.
    // V2 Protocol response will be the proto sync.
    m_v2ProtocolEnabled = deserializeWord(data) == OMVProto::SYNC_WORD;
    m_port->enableV2Protocol(m_v2ProtocolEnabled);
}

void OMVSession::doCheckProtocolVersionCplSplit(QByteArray &data)
{
    if(data.size())
    {
        // V1 Protocol response will be 0/1.
        // V2 Protocol response will be the proto sync.
        m_v2ProtocolEnabled = deserializeWord(data) == OMVProto::SYNC_WORD;
        m_port->enableV2Protocol(m_v2ProtocolEnabled);
    }

}

void OMVSession::doCloseCpl()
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
}

bool OMVSession::getTimeout()
{
    bool timeout = m_timeout;
    m_timeout = false;
    return timeout;
}

bool OMVSession::queueisEmpty() const
{
    return m_postedQueue.isEmpty() && m_completionQueue.isEmpty();
}

bool OMVSession::frameSizeDumpQueued() const
{
    return m_completionQueue.contains(USBDBG_FRAME_SIZE_CPL) ||
           m_completionQueue.contains(USBDBG_FRAME_DUMP_CPL) ||
           m_completionQueue.contains(USBDBG_FRAME_DUMP_UNLOCK_CPL) ||
           m_completionQueue.contains(V2_FRAME_BUFFER_DATA_CPL);
}

bool OMVSession::getScriptRunningQueued() const
{
    return m_completionQueue.contains(USBDBG_SCRIPT_RUNNING_CPL) ||
           m_completionQueue.contains(V2_SCRIPT_RUNNING_CPL);
}

bool OMVSession::getAttributeQueued() const
{
    return m_completionQueue.contains(USBDBG_ATTR_READ_CPL);
}

bool OMVSession::getTxBufferQueued() const
{
    return m_completionQueue.contains(USBDBG_TX_BUF_LEN_CPL) ||
           m_completionQueue.contains(USBDBG_TX_BUF_CPL) ||
           m_completionQueue.contains(V2_PRINT_DATA_CPL);
}

bool OMVSession::getStateQueued() const
{
    return m_completionQueue.contains(USBDBG_GET_STATE_CPL) ||
           m_completionQueue.contains(USBDBG_FRAME_DUMP_CPL) ||
           m_completionQueue.contains(USBDBG_FRAME_DUMP_UNLOCK_CPL) ||
           m_completionQueue.contains(V2_GET_STATE_CPL);
}

bool OMVSession::readProfileQueued() const
{
    return m_completionQueue.contains(USBDBG_PROFILE_SIZE_CPL) ||
           m_completionQueue.contains(USBDBG_PROFILE_DUMP_CPL) ||
           m_completionQueue.contains(V2_PROFILE_DATA_CPL);
}

bool OMVSession::getMemoryStatsQueued() const
{
    return m_completionQueue.contains(V2_MEMORY_STATS_CPL);
}

bool OMVSession::getSystemInfoQueued() const
{
    return m_completionQueue.contains(V2_SYSTEM_INFO_CPL);
}

bool OMVSession::getProtocolStatsQueued() const
{
    return m_completionQueue.contains(V2_PROTOCOL_STATS_CPL);
}

bool OMVSession::readChannelsQueued() const
{
    return m_completionQueue.contains(V2_READ_CHANNELS_CPL);
}

void OMVSession::checkProtocolVerison(bool splitCommand)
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
            m_postedQueue.enqueue(OMVV1Command(part,
                                                                (i == (ii - USBDBG_LEN)) ? len : 0,
                                                                SCRIPT_RUNNING_START_DELAY,
                                                                SCRIPT_RUNNING_END_DELAY,
                                                                true, false, i == 0, true));
            m_completionQueue.enqueue(CHECK_PROTOCOL_VERSION_CPL_SPLIT);
        }
    }
    else
    {
        m_postedQueue.enqueue(OMVV1Command(buffer,
                                                            len,
                                                            SCRIPT_RUNNING_START_DELAY,
                                                            SCRIPT_RUNNING_END_DELAY,
                                                            true, false, len > 0, true));
        m_completionQueue.enqueue(CHECK_PROTOCOL_VERSION_CPL);
    }

    command();
}

void OMVSession::forceV2Protocol()
{
    // For a network link the protocol is known to be V2, so skip checkProtocolVerison()'s
    // detection probe entirely -- on a lossy link that probe's 5s no-resend read_timeout stalls
    // the connect. This sets the same state the probe's response handler would (see above): the
    // V2 flag here, and the port's V2 mode via enableV2Protocol(). No response to wait for.
    m_v2ProtocolEnabled = true;
    m_port->enableV2Protocol(true);
}

void OMVSession::close()
{
    if (m_v2ProtocolEnabled) {
        m_completionQueue.enqueue(V2_CLOSE_CPL);
        m_port->close();
        return;
    }

    m_postedQueue.enqueue(OMVV1Command(QByteArray(),
                                                        int(),
                                                        int(),
                                                        int()));
    m_completionQueue.enqueue(CLOSE_CPL);
    command();
}

QByteArray OMVSession::pasrsePrintData(const QByteArray &data)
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

} // namespace session
} // namespace omv
