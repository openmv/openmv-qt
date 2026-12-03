/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2023-2026 OpenMV, LLC.
 *
 * OpenMVPluginIO's commands for the old (v1) serial bootloader: start, reset, query, and
 * erasing and writing the internal and QSPI flash.
 */

#include "omv_session.h"
#include "omv_constants.h"

#include "omv_crc.h"
#include "omv_session_p.h"

namespace OpenMV {
namespace Internal {

void OpenMVPluginIO::bootloaderStart()
{
    if (m_v2ProtocolEnabled) {
        QTimer::singleShot(0, this, [this] {gotBootloaderStart(false, int());});
        return;
    }

    QByteArray buffer;
    serializeLong(buffer, __BOOTLDR_START);
    m_postedQueue.enqueue(OpenMVPluginSerialPortCommand(buffer,
                                                        BOOTLDR_START_RESPONSE_LEN,
                                                        BOOTLDR_START_START_DELAY,
                                                        BOOTLDR_START_END_DELAY,
                                                        !m_bootloaderFastMode));
    m_completionQueue.enqueue(BOOTLDR_START_CPL);
    command();
}

void OpenMVPluginIO::bootloaderReset()
{
    if (m_v2ProtocolEnabled) {
        QTimer::singleShot(0, this, [this] {bootloaderResetDone(false);});
        return;
    }

    QByteArray buffer;
    serializeLong(buffer, __BOOTLDR_RESET);
    m_postedQueue.enqueue(OpenMVPluginSerialPortCommand(buffer,
                                                        int(),
                                                        BOOTLDR_RESET_START_DELAY,
                                                        BOOTLDR_RESET_END_DELAY,
                                                        !m_bootloaderFastMode));
    m_completionQueue.enqueue(BOOTLDR_RESET_CPL);
    command();
}

void OpenMVPluginIO::flashErase(int sector)
{
    if (m_v2ProtocolEnabled) {
        QTimer::singleShot(0, this, [this] {flashEraseDone(false);});
        return;
    }

    QByteArray buffer;
    serializeLong(buffer, __BOOTLDR_ERASE);
    serializeLong(buffer, sector);

    if(m_bootloaderFastMode)
    {
        buffer.append(QByteArray((m_bootloaderHS ? HS_CHUNK_SIZE : FS_CHUNK_SIZE) - 4, 0)); // padding
        // Add non-posted command to ensure sync (also ensures that the packet is not a multiple of 64 bytes)
        serializeLong(buffer, __BOOTLDR_QUERY);
        m_postedQueue.enqueue(OpenMVPluginSerialPortCommand(buffer,
                                                            BOOTLDR_QUERY_RESPONSE_LEN,
                                                            BOOTLDR_ERASE_START_DELAY,
                                                            BOOTLDR_ERASE_END_DELAY,
                                                            !m_bootloaderFastMode));
    }
    else
    {
        m_postedQueue.enqueue(OpenMVPluginSerialPortCommand(buffer,
                                                            int(),
                                                            BOOTLDR_ERASE_START_DELAY,
                                                            BOOTLDR_ERASE_END_DELAY));
    }

    m_completionQueue.enqueue(BOOTLDR_ERASE_CPL);
    command();
}

void OpenMVPluginIO::flashWrite(const QByteArray &data)
{
    if (m_v2ProtocolEnabled) {
        QTimer::singleShot(0, this, [this] {flashWriteDone(false);});
        return;
    }

    QByteArray buffer;
    serializeLong(buffer, __BOOTLDR_WRITE);
    buffer.append(data);

    if(m_bootloaderFastMode)
    {
        if(isMacHost() && (buffer.size() == (m_bootloaderHS ? HS_EP_SIZE : FS_EP_SIZE)))
        {
            // Add non-posted command to ensure sync (also ensures that the packet is not a multiple of 64 bytes)
            serializeLong(buffer, __BOOTLDR_QUERY);
            m_postedQueue.enqueue(OpenMVPluginSerialPortCommand(buffer,
                                                                BOOTLDR_QUERY_RESPONSE_LEN,
                                                                BOOTLDR_WRITE_START_DELAY,
                                                                BOOTLDR_WRITE_END_DELAY,
                                                                !m_bootloaderFastMode));
        }
        else
        {
            m_postedQueue.enqueue(OpenMVPluginSerialPortCommand(buffer,
                                                                int(),
                                                                BOOTLDR_WRITE_START_DELAY,
                                                                BOOTLDR_WRITE_END_DELAY,
                                                                !m_bootloaderFastMode));
        }
    }
    else
    {
        m_postedQueue.enqueue(OpenMVPluginSerialPortCommand(buffer,
                                                            int(),
                                                            BOOTLDR_WRITE_START_DELAY,
                                                            BOOTLDR_WRITE_END_DELAY));
    }

    m_completionQueue.enqueue(BOOTLDR_WRITE_CPL);
    command();
}

void OpenMVPluginIO::bootloaderQuery()
{
    if (m_v2ProtocolEnabled) {
        QTimer::singleShot(0, this, [this] {bootloaderQueryDone(int(), int(), int());});
        return;
    }

    QByteArray buffer;
    serializeLong(buffer, __BOOTLDR_QUERY);
    m_postedQueue.enqueue(OpenMVPluginSerialPortCommand(buffer,
                                                        BOOTLDR_QUERY_RESPONSE_LEN,
                                                        BOOTLDR_QUERY_START_DELAY,
                                                        BOOTLDR_QUERY_END_DELAY,
                                                        !m_bootloaderFastMode));
    m_completionQueue.enqueue(BOOTLDR_QUERY_CPL);
    command();
}

void OpenMVPluginIO::bootloaderQSPIFErase(int sector)
{
    if (m_v2ProtocolEnabled) {
        QTimer::singleShot(0, this, [this] {bootloaderQSPIFEraseDone(false);});
        return;
    }

    QByteArray buffer;
    serializeLong(buffer, __BOOTLDR_QSPIF_ERASE);
    serializeLong(buffer, sector);

    if(m_bootloaderFastMode)
    {
        buffer.append(QByteArray((m_bootloaderHS ? HS_CHUNK_SIZE : FS_CHUNK_SIZE) - 4, 0)); // padding
        // Add non-posted command to ensure sync (also ensures that the packet is not a multiple of 64 bytes)
        serializeLong(buffer, __BOOTLDR_QUERY);
        m_postedQueue.enqueue(OpenMVPluginSerialPortCommand(buffer,
                                                            BOOTLDR_QUERY_RESPONSE_LEN,
                                                            BOOTLDR_QSPIF_ERASE_START_DELAY,
                                                            BOOTLDR_QSPIF_ERASE_END_DELAY,
                                                            !m_bootloaderFastMode));
    }
    else
    {
        m_postedQueue.enqueue(OpenMVPluginSerialPortCommand(buffer,
                                                            int(),
                                                            BOOTLDR_QSPIF_ERASE_START_DELAY,
                                                            BOOTLDR_QSPIF_ERASE_END_DELAY));
    }

    m_completionQueue.enqueue(BOOTLDR_QSPIF_ERASE_CPL);
    command();
}

void OpenMVPluginIO::bootloaderQSPIFWrite(const QByteArray &data)
{
    if (m_v2ProtocolEnabled) {
        QTimer::singleShot(0, this, [this] {bootloaderQSPIFWriteDone(false);});
        return;
    }

    QByteArray buffer;
    serializeLong(buffer, __BOOTLDR_QSPIF_WRITE);
    buffer.append(data);

    if(m_bootloaderFastMode)
    {
        if(isMacHost() && (buffer.size() == (m_bootloaderHS ? HS_EP_SIZE : FS_EP_SIZE)))
        {
            // Add non-posted command to ensure sync (also ensures that the packet is not a multiple of 64 bytes)
            serializeLong(buffer, __BOOTLDR_QUERY);
            m_postedQueue.enqueue(OpenMVPluginSerialPortCommand(buffer,
                                                                BOOTLDR_QUERY_RESPONSE_LEN,
                                                                BOOTLDR_QSPIF_WRITE_START_DELAY,
                                                                BOOTLDR_QSPIF_WRITE_END_DELAY,
                                                                !m_bootloaderFastMode));
        }
        else
        {
            m_postedQueue.enqueue(OpenMVPluginSerialPortCommand(buffer,
                                                                int(),
                                                                BOOTLDR_QSPIF_WRITE_START_DELAY,
                                                                BOOTLDR_QSPIF_WRITE_END_DELAY,
                                                                !m_bootloaderFastMode));
        }
    }
    else
    {
        m_postedQueue.enqueue(OpenMVPluginSerialPortCommand(buffer,
                                                            int(),
                                                            BOOTLDR_QSPIF_WRITE_START_DELAY,
                                                            BOOTLDR_QSPIF_WRITE_END_DELAY));
    }

    m_completionQueue.enqueue(BOOTLDR_QSPIF_WRITE_CPL);
    command();
}

void OpenMVPluginIO::bootloaderQSPIFLayout()
{
    if (m_v2ProtocolEnabled) {
        QTimer::singleShot(0, this, [this] {bootloaderQSPIFLayoutDone(int(), int(), int());});
        return;
    }

    QByteArray buffer;
    serializeLong(buffer, __BOOTLDR_QSPIF_LAYOUT);
    m_postedQueue.enqueue(OpenMVPluginSerialPortCommand(buffer,
                                                        BOOTLDR_QSPIF_LAYOUT_RESPONSE_LEN,
                                                        BOOTLDR_QSPIF_LAYOUT_START_DELAY,
                                                        BOOTLDR_QSPIF_LAYOUT_END_DELAY,
                                                        !m_bootloaderFastMode));
    m_completionQueue.enqueue(BOOTLDR_QSPIF_LAYOUT_CPL);
    command();
}

void OpenMVPluginIO::bootloaderQSPIFMemtest()
{
    if (m_v2ProtocolEnabled) {
        QTimer::singleShot(0, this, [this] {bootloaderQSPIFMemtestDone(false);});
        return;
    }

    QByteArray buffer;
    serializeLong(buffer, __BOOTLDR_QSPIF_MEMTEST);
    m_postedQueue.enqueue(OpenMVPluginSerialPortCommand(buffer,
                                                        BOOTLDR_QSPIF_MEMTEST_RESPONSE_LEN,
                                                        BOOTLDR_QSPIF_MEMTEST_START_DELAY,
                                                        BOOTLDR_QSPIF_MEMTEST_END_DELAY,
                                                        !m_bootloaderFastMode));
    m_completionQueue.enqueue(BOOTLDR_QSPIF_MEMTEST_CPL);
    command();
}

} // namespace Internal
} // namespace OpenMV
