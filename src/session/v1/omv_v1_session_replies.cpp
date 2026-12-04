/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2023-2026 OpenMV, LLC.
 *
 * OMVSession's handling of each reply in the old (v1) protocol: one function per
 * completion code, called from commandSucceeded().
 */

#include "omv_session.h"
#include "omv_constants.h"

#include "omv_crc.h"
#include "omv_session_p.h"

namespace omv {
namespace session {

void OMVSession::doUsbdbgFwVersionCpl(QByteArray &data)
{
    // The optimizer will mess up the order if executed in emit.
    m_firmwareMajor = deserializeLong(data);
    m_firmwareMinor = deserializeLong(data);
    m_firmwarePatch = deserializeLong(data);
    emit firmwareVersion(m_firmwareMajor, m_firmwareMinor, m_firmwarePatch);
}

void OMVSession::doUsbdbgFrameSizeCpl(QByteArray &data)
{
    // The optimizer will mess up the order if executed in doFrameSizeCpl.
    int w = deserializeLong(data);
    int h = deserializeLong(data);
    int bpp = deserializeLong(data);
    doFrameSizeCpl(w, h, bpp);
}

void OMVSession::doUsbdbgFrameDumpCpl(QByteArray &data)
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
    else if((m_completionQueue.size() > 1) && (m_completionQueue.at(1) == USBDBG_FRAME_DUMP_CPL))
    {
        // A frame larger than the MTU is read in pieces, queued one behind the other
        // (doFrameSizeCpl()): more of this frame is on its way, so keep what has arrived. With the
        // default MTU a frame is one read and this never applies.
    }
    // DISABLED - NOT REQUIRED - FIXING ZLP OVERLAP WAS WHY THINGS STALL - REMOVE AFTER TRIAL PERIOD
    //
    // else
    // {
    //     QByteArray buffer;
    //     serializeByte(buffer, __USBDBG_CMD);
    //     serializeByte(buffer, __USBDBG_FRAME_DUMP);
    //     serializeLong(buffer, FRAME_DUMP_UNLOCK_RESPONSE_LEN);
    //     m_postedQueue.push_front(OMVV1Command(buffer, FRAME_DUMP_UNLOCK_RESPONSE_LEN, FRAME_DUMP_UNLOCK_START_DELAY, FRAME_DUMP_UNLOCK_END_DELAY));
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

}

// GCOVR_EXCL_START: the frame dump's unlock step is commented out (see doUsbdbgFrameDumpCpl): nothing queues this
void OMVSession::doUsbdbgFrameDumpUnlockCpl()
{
    m_frameSizeW = int();
    m_frameSizeH = int();
    m_frameSizeBPP = int();
    m_pixelBuffer.clear();
    emit frameBufferEmpty(true);
}
// GCOVR_EXCL_STOP

void OMVSession::doUsbdbgArchStrCpl(QByteArray &data)
{
    m_archString = QString::fromUtf8(data.append('\0').split(0).takeFirst());
    emit archString(m_archString);
}

void OMVSession::doUsbdbgLearnMtuCpl(QByteArray &data)
{
    m_mtu = deserializeLong(data);
    emit learnedMTU(true);
}

void OMVSession::doUsbdbgScriptExecCpl0()
{

}

void OMVSession::doUsbdbgScriptExecCpl1()
{
    emit scriptExecDone();
}

void OMVSession::doUsbdbgScriptStopCpl()
{
    emit scriptStopDone();
}

void OMVSession::doUsbdbgScriptRunningCpl(QByteArray &data)
{
    emit scriptRunning(deserializeLong(data));
}

void OMVSession::doUsbdbgTemplateSaveCpl0()
{

}

void OMVSession::doUsbdbgTemplateSaveCpl1()
{
    emit templateSaveDone();
}

void OMVSession::doUsbdbgDescriptorSaveCpl0()
{

}

void OMVSession::doUsbdbgDescriptorSaveCpl1()
{
    emit descriptorSaveDone();
}

void OMVSession::doUsbdbgAttrReadCpl(QByteArray &data)
{
    emit attribute(deserializeByte(data));
}

void OMVSession::doUsbdbgAttrReadCpl0()
{

}

void OMVSession::doUsbdbgAttrReadCpl1(QByteArray &data)
{
    emit attribute(deserializeByte(data));
}

void OMVSession::doUsbdbgAttrWriteCpl0()
{

}

void OMVSession::doUsbdbgAttrWriteCpl1()
{
    emit setAttrributeDone();
}

void OMVSession::doUsbdbgAttrWriteCpl()
{
    emit setAttrributeDone();
}

void OMVSession::doUsbdbgSysResetCpl()
{
    emit sysResetDone();
}

void OMVSession::doUsbdbgFbEnableCpl()
{
    emit fbEnableDone();
}

void OMVSession::doUsbdbgFbEnableCpl0()
{

}

void OMVSession::doUsbdbgFbEnableCpl1()
{
    emit fbEnableDone();
}

// GCOVR_EXCL_START: v1 jpegEnable() is commented out (see omv_session_commands.cpp): nothing queues this
void OMVSession::doUsbdbgJpegEnableCpl()
{
    emit jpegEnableDone();
}

void OMVSession::doUsbdbgJpegEnableCpl0()
{

}

void OMVSession::doUsbdbgJpegEnableCpl1()
{
    emit jpegEnableDone();
}
// GCOVR_EXCL_STOP

void OMVSession::doUsbdbgTxBufLenCpl(QByteArray &data)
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
            m_postedQueue.push_front(OMVV1Command(buffer, new_len, TX_BUF_START_DELAY, TX_BUF_END_DELAY, true, true));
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

}

void OMVSession::doUsbdbgTxBufCpl(QByteArray &data)
{
    m_lineBuffer.append(data);
    doTxBufCpl();
}

void OMVSession::doUsbdbgSensorIdCpl(QByteArray &data)
{
    m_sensorID = deserializeLong(data);
    emit sensorIdDone(QList<int>() << m_sensorID);
}

void OMVSession::doUsbdbgTxInputCpl0()
{

}

void OMVSession::doUsbdbgTxInputCpl1()
{

}

void OMVSession::doUsbdbgTimeInputCpl0()
{

}

void OMVSession::doUsbdbgTimeInputCpl1()
{

}

void OMVSession::doUsbdbgGetStateCpl(QByteArray &data)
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

}

void OMVSession::doUsbdbgProfileSizeCpl(QByteArray &data)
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
        m_postedQueue.push_front(OMVV1Command(buffer, m_record_count * m_record_size, PROFILE_DUMP_START_DELAY, PROFILE_DUMP_END_DELAY, true, true));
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

}

void OMVSession::doUsbdbgProfileDumpCpl(QByteArray &data)
{
    // Packed, by the pragma every compiler has (GCC's attribute isn't MSVC's).
#pragma pack(push, 1)
    typedef struct profile_record_raw {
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
#pragma pack(pop)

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
}

void OMVSession::doUsbdbgSetProfileMode0Cpl()
{

}

void OMVSession::doUsbdbgSetProfileMode1Cpl()
{
    emit setProfileModeDone();
}

void OMVSession::doUsbdbgSetEvtCntr0Cpl()
{

}

void OMVSession::doUsbdbgSetEvtCntr1Cpl()
{
    emit setEventCounterDone();
}

void OMVSession::doUsbdbgProfileResetCpl()
{
    emit profileResetDone();
}

} // namespace session
} // namespace omv
