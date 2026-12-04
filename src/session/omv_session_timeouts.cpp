/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2023-2026 OpenMV, LLC.
 *
 * OMVSession's handling of a command that got no reply: what each command reports when it
 * fails, by completion code.
 */

#include "omv_session.h"
#include "omv_constants.h"

#include "omv_crc.h"
#include "omv_session_p.h"

namespace omv {
namespace session {

// A command got no reply: answer it, and every command queued behind it, as failed.
void OMVSession::commandTimedOut()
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
            // GCOVR_EXCL_START: the frame dump's unlock step is commented out (see doUsbdbgFrameDumpCpl): nothing queues this
            case USBDBG_FRAME_DUMP_UNLOCK_CPL:
            {
                m_frameSizeW = int();
                m_frameSizeH = int();
                m_frameSizeBPP = int();
                m_pixelBuffer.clear();
                emit frameBufferEmpty(true);
                break;
            }
            // GCOVR_EXCL_STOP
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
            // GCOVR_EXCL_START: v1 jpegEnable() is commented out (see omv_session_commands.cpp): nothing queues this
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
            // GCOVR_EXCL_STOP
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

} // namespace session
} // namespace omv
