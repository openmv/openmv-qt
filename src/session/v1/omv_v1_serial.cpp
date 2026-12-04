/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2023-2026 OpenMV, LLC.
 *
 * The serial thread's side of the old (v1) protocol: the transport. It writes a command and
 * reads back the number of bytes the command says to expect; the transaction layer (what the
 * commands are and what the replies mean) is on the caller's side, in OMVSession.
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

// Serial-terminal debug-logging verbosity for the v1 protocol, driven by the
// Serial Terminal debug button (0 off, 1 commands, 2 + the chunk-dump packets
// that make up frame/print reads, 3 + a capped hex preview of each payload).
// Read on the serial thread, set on the GUI thread, hence atomic. All v1 logging
// lives here (on the serial thread, where the actual I/O happens) so the lines
// stay in wire order and interleave correctly with the v2 OMVCamera logs --
// which also run on this thread -- instead of racing in from the GUI thread.
static QAtomicInt s_debugLevel(0);

void OMVSerialThread::setDebugLevel(int level)
{
    s_debugLevel.storeRelaxed(level);
}

static const char *v1CmdName(int op)
{
    switch (op) {
    case __USBDBG_FW_VERSION:      return "FW_VERSION";
    case __USBDBG_FRAME_SIZE:      return "FRAME_SIZE";
    case __USBDBG_FRAME_DUMP:      return "FRAME_DUMP";
    case __USBDBG_ARCH_STR:        return "ARCH_STR";
    case __USBDBG_LEARN_MTU:       return "LEARN_MTU";      // GCOVR_EXCL_LINE: sent by learnMTU(), which has its own log
    case __USBDBG_SCRIPT_EXEC:     return "SCRIPT_EXEC";
    case __USBDBG_SCRIPT_STOP:     return "SCRIPT_STOP";
    case __USBDBG_SCRIPT_SAVE:     return "SCRIPT_SAVE";    // GCOVR_EXCL_LINE: the session has no command that sends it
    case __USBDBG_SCRIPT_RUNNING:  return "SCRIPT_RUNNING";
    case __USBDBG_TEMPLATE_SAVE:   return "TEMPLATE_SAVE";
    case __USBDBG_DESCRIPTOR_SAVE: return "DESCRIPTOR_SAVE";
    case __USBDBG_ATTR_READ:       return "ATTR_READ";
    case __USBDBG_ATTR_READ_2:     return "ATTR_READ_2";
    case __USBDBG_ATTR_WRITE:      return "ATTR_WRITE";
    case __USBDBG_SYS_RESET:       return "SYS_RESET";
    case __USBDBG_SYS_RESET_TO_BL: return "SYS_RESET_TO_BL";
    case __USBDBG_FB_ENABLE:       return "FB_ENABLE";
    case __USBDBG_TX_BUF_LEN:      return "TX_BUF_LEN";
    case __USBDBG_TX_BUF:          return "TX_BUF";
    case __USBDBG_SENSOR_ID:       return "SENSOR_ID";
    case __USBDBG_TX_INPUT:        return "TX_INPUT";
    case __USBDBG_TIME_INPUT:      return "TIME_INPUT";
    case __USBDBG_GET_STATE:       return "GET_STATE";
    case __USBDBG_PROFILE_SIZE:    return "PROFILE_SIZE";
    case __USBDBG_PROFILE_DUMP:    return "PROFILE_DUMP";
    case __USBDBG_SET_PROFILE_MODE:return "SET_PROFILE_MODE";
    case __USBDBG_SET_EVT_CNTR:    return "SET_EVT_CNTR";
    case __USBDBG_PROFILE_RESET:   return "PROFILE_RESET";
    default:                       return nullptr;
    }
}

// True when `data` holds a complete V2 packet header that passes its CRC16:
// little-endian sync word, then the 10-byte header whose last two bytes are the
// CRC16 of the first eight (exactly what OMVTransport validates). REPL text can't
// produce one - the sync bytes 0xAA 0xD5 are not ASCII and the CRC must match.
static bool containsV2Header(const QByteArray &data)
{
    const int headerSize = OMVProto::HEADER_SIZE;
    const quint8 syncLo = quint8(OMVProto::SYNC_WORD & 0xFF);
    const quint8 syncHi = quint8((OMVProto::SYNC_WORD >> 8) & 0xFF);

    for (int i = 0; (i + headerSize) <= data.size(); i++) {
        if ((quint8(data.at(i)) != syncLo) || (quint8(data.at(i + 1)) != syncHi)) {
            continue;
        }

        const quint16 crc = quint16(quint8(data.at(i + headerSize - 2)))
                          | (quint16(quint8(data.at(i + headerSize - 1))) << 8);

        if (crc16(QByteArrayView(data.constData() + i, headerSize - 2)) == crc) {
            return true;
        }
    }

    return false;
}

// V1 protocol
//
// Serial thread only implements the transport layer of the protocol.
// The GUI thread implements the transaction layer.

void OMVSerialThreadWorker::write(const QByteArray &data, int startWait, int stopWait, int timeout)
{
    if(m_port)
    {
        QString portName = m_port->portName();

        for(int i = 0; i < WRITE_LOOPS; i++)
        {
            if(!m_port)
            {
                // GCOVR_EXCL_START: WRITE_LOOPS is 1 (retries are disabled), so the port is never gone at the top of the loop
                m_port = OMVPortFactory::createPort(portName, this);
                // QSerialPort is buggy unless this is set.
                m_port->setReadBufferSize(READ_BUFFER_SIZE);

                if((!m_port->setBaudRate(OPENMVCAM_BAUD_RATE))
                || (!m_port->open(QIODevice::ReadWrite))
                || (!m_port->setDataTerminalReady(true)))
                {
                    delete m_port;
                    m_port = OMVPortFactory::createPort(portName, this);
                    // QSerialPort is buggy unless this is set.
                    m_port->setReadBufferSize(READ_BUFFER_SIZE);

                    if((!m_port->setBaudRate(OPENMVCAM_BAUD_RATE_2))
                    || (!m_port->open(QIODevice::ReadWrite))
                    || (!m_port->setDataTerminalReady(true)))
                    {
                        delete m_port;
                        m_port = Q_NULLPTR;
                    }
                }
                // GCOVR_EXCL_STOP
            }

            if(m_port)
            {
                if(startWait)
                {
                    QThread::msleep(startWait);
                }

                m_port->clearError();

                if(m_port->write(data) != data.size())
                {
                    delete m_port;
                    m_port = Q_NULLPTR;
                }
                else
                {
                    m_port->flush(); // ignore return

                    QElapsedTimer elaspedTimer;
                    elaspedTimer.start();

                    while(m_port->bytesToWrite())
                    {
                        m_port->waitForBytesWritten(1);

                        if(m_port->bytesToWrite() && elaspedTimer.hasExpired(timeout))
                        {
                            break;
                        }
                    }

                    if(m_port->bytesToWrite())
                    {
                        delete m_port;
                        m_port = Q_NULLPTR;
                    }
                    else if(stopWait)
                    {
                        QThread::msleep(stopWait);
                    }
                }
            }

            if(m_port)
            {
                break;
            }

            if (WRITE_DELAY)
            {
                QThread::msleep(WRITE_DELAY);
            }
        }
    }
}

// Find the largest read the link carries in one go: try sizes from LEARN_MTU_MAX down, halving,
// until one comes back whole. Reports the size, or failure (and drops the port).
void OMVSerialThreadWorker::learnMTU()
{
    bool ok = false;

    for(int i = LEARN_MTU_MAX; i >= LEARN_MTU_MIN; i /= 2)
    {
        QByteArray learnMTU;
        serializeByte(learnMTU, __USBDBG_CMD);
        serializeByte(learnMTU, __USBDBG_LEARN_MTU);
        serializeLong(learnMTU, i - 1);

        write(learnMTU, LEARN_MTU_START_DELAY, LEARN_MTU_END_DELAY, LEARN_MTU_WRITE_TIMEOUT);

        if(!m_port)
        {
            break;
        }
        else
        {
            QByteArray response;
            QElapsedTimer elaspedTimer;
            elaspedTimer.start();

            do
            {
                m_port->waitForReadyRead(1);
                response.append(m_port->readAll());
            }
            while((response.size() < (i - 1)) && (!elaspedTimer.hasExpired(LEATN_MTU_READ_TIMEOUT)));

            if(response.size() >= (i - 1))
            {
                QByteArray temp;
                serializeLong(temp, (i - 1));
                emit commandResult(OMVV1CommandResult(true, temp));
                ok = true;
                break;
            }
        }
    }

    if(!ok)
    {
        if(m_port)
        {
            delete m_port;
            m_port = Q_NULLPTR;
        }

        emit commandResult(OMVV1CommandResult(false, QByteArray()));
    }
}

// Read and discard whatever the camera is sending until it has been quiet for the flush timeout
// (or the maximum is up). For the protocol probe, also note whether a v2 packet went by.
void OMVSerialThreadWorker::drainBeforeCommand(const OMVV1Command &command, const QJsonObject &obj)
{
    int flush_timeout = FLUSH_TIMEOUT;
    int override_flush_timeout = obj.value(QStringLiteral("overrideFlushTimeout")).toInt(-1);
    if (override_flush_timeout >= 0) flush_timeout = override_flush_timeout;

    int flush_max_timeout = FLUSH_MAX_TIMEOUT;
    int override_flush_max_timeout = obj.value(QStringLiteral("overrideFlushMaxTimeout")).toInt(-1);
    if (override_flush_max_timeout >= 0) flush_max_timeout = override_flush_max_timeout;

    QElapsedTimer elaspedTimer;
    elaspedTimer.start();

    // The camera may never stop sending data, so don't wait forever for the port to go idle.
    QElapsedTimer flushTimer;
    flushTimer.start();

    // For the protocol probe, watch the drained bytes for a V2 packet. A
    // camera already in V2 debug mode may never go idle (a script printing
    // in a loop makes it send a stdout notify event every 50 ms), so once
    // one is seen stop draining and answer the probe as V2 below. Keep the
    // last HEADER_SIZE - 1 bytes so a header split across reads is found.
    QByteArray probeTail;
    bool probeSawV2 = false;

    do
    {
        m_port->waitForReadyRead(0);

        QByteArray data = m_port->readAll();

        if(!data.isEmpty())
        {
            elaspedTimer.restart();

            if(command.m_protocolProbe)
            {
                probeTail.append(data);

                if(containsV2Header(probeTail))
                {
                    probeSawV2 = true;
                    break;
                }

                probeTail = probeTail.right(OMVProto::HEADER_SIZE - 1);
            }
        }
    }
    while((!elaspedTimer.hasExpired(flush_timeout)) && (!flushTimer.hasExpired(flush_max_timeout)));

    if(command.m_protocolProbe)
    {
        m_probeSawV2 = probeSawV2; // the drain runs on the probe's first part only
    }
}

// The probe, for a camera already seen to be in v2 mode: nothing is written; the answer a v2
// camera gives (the sync word) is reported to whichever part of the probe expects one.
void OMVSerialThreadWorker::answerProbeAsV2(const OMVV1Command &command)
{
    QByteArray response;

    if(command.m_responseLen > 0)
    {
        serializeWord(response, OMVProto::SYNC_WORD);
        response.append(QByteArray(qMax(0, command.m_responseLen - int(response.size())), char(0)));
        response = response.left(command.m_responseLen);
    }

    if(s_debugLevel.loadRelaxed() >= 1)
    {
        omv::OMVDebug().noquote().nospace()
            << "🔎 Probe  V2 packets seen while draining - skipping the V1/V2 probe write";
    }

    emit commandResult(OMVV1CommandResult(true, response));
}

// The debug log's line for a command being written.
void OMVSerialThreadWorker::logSend(const OMVV1Command &command, int dbgOp, int dbgLevel)
{
    const char *name = v1CmdName(dbgOp);
    // dbgOp < 0 means this write isn't a __USBDBG_CMD header -- it's the payload a
    // two-phase command (e.g. SCRIPT_EXEC, TIME_INPUT) sends in a follow-up write --
    // so show no name rather than a bogus 0xFF opcode.
    const QString nameStr = name ? QString::fromLatin1(name)
        : (dbgOp >= 0) ? QStringLiteral("0x%1").arg(dbgOp & 0xFF, 2, 16, QChar('0')).toUpper()
        : QString();
    // Fixed-width columns so fields line up across rows for easy scanning.
    omv::OMVDebug d;
    d.noquote().nospace()
        << "➡️ Send  " << nameStr.leftJustified(16)
        << " length=" << QString::number(command.m_data.size()).rightJustified(7)
        << " time="   << QStringLiteral("%1ms").arg(QDateTime::currentMSecsSinceEpoch() % 10000).leftJustified(6)
        << " "        << QString().leftJustified(7); // stall column (Send never stalls)
    if(dbgLevel >= 3) d << " bytes=" << QString::fromLatin1(command.m_data.left(64).toHex(' '));
}

// Read the command's reply: as many bytes as it says to expect, within the read timeout -- or,
// for a command that may be cut short, until the link stalls. Reports the reply, or failure
// (and drops the port).
void OMVSerialThreadWorker::readResponse(const OMVV1Command &command, const QJsonObject &obj, bool dbgLog, int dbgLevel)
{
    int read_timeout = m_port->readTimeoutMs();
    int override_read_timeout = obj.value(QStringLiteral("overrideReadTimeout")).toInt(-1);
    if (override_read_timeout >= 0) read_timeout = override_read_timeout;

    int read_stall_timeout = m_port->readStallTimeoutMs();
    int override_read_stall_timeout = obj.value(QStringLiteral("overrideReadStallTimeout")).toInt(-1);
    if (override_read_stall_timeout >= 0) read_stall_timeout = override_read_stall_timeout;

    QByteArray response;
    int responseLen = command.m_responseLen;
    QElapsedTimer elaspedTimer;
    elaspedTimer.start();

    bool readStallHappened = false;

    do
    {
        m_port->waitForReadyRead(0);

        QByteArray data = m_port->readAll();
        response.append(data);

        if(!data.isEmpty())
        {
            elaspedTimer.restart();
        }

        // This code helps clear out read stalls where the OS received the data but then doesn't return it to the application.
        //
        // This happens on windows machines generally.

        if((response.size() < responseLen) && elaspedTimer.hasExpired(read_stall_timeout) && command.m_commandAbortOkay)
        {
            readStallHappened = true;
            break;
        }
    }
    while((response.size() < responseLen) && (!elaspedTimer.hasExpired(read_timeout)));

    if((response.size() >= responseLen) || readStallHappened)
    {
        if(dbgLog)
        {
            omv::OMVDebug d;
            d.noquote().nospace()
                << "⬅️ Recv  " << QStringLiteral("ok").leftJustified(16)
                << " length=" << QString::number(response.size()).rightJustified(7)
                << " time="   << QStringLiteral("%1ms").arg(QDateTime::currentMSecsSinceEpoch() % 10000).leftJustified(6)
                << " "        << (readStallHappened ? QStringLiteral("[stall]") : QString()).leftJustified(7);
            if(dbgLevel >= 3) d << " bytes=" << QString::fromLatin1(response.left(64).toHex(' '));
        }

        emit commandResult(OMVV1CommandResult(true, response.left(command.m_responseLen)));
    }
    else
    {
        if(dbgLog)
        {
            omv::OMVDebug d;
            d.noquote().nospace()
                << "⬅️ Recv  " << QStringLiteral("FAIL").leftJustified(16)
                << " length=" << QString::number(response.size()).rightJustified(7)
                << " time="   << QStringLiteral("%1ms").arg(QDateTime::currentMSecsSinceEpoch() % 10000).leftJustified(6)
                << " "        << QString().leftJustified(7) // stall column (timeout, not stall)
                << " (timeout, wanted " << responseLen << ")";
        }

        if(m_port)
        {
            delete m_port;
            m_port = Q_NULLPTR;
        }

        emit commandResult(OMVV1CommandResult(false, QByteArray()));
    }
}

// Execute commands slowly so as to not overload the OpenMV Cam board.
void OMVSerialThreadWorker::waitAfterCommand(const QJsonObject &obj)
{
    int per_command_wait = isMacHost() ? 2 : 1;
    int override_per_command_wait = obj.value(QStringLiteral("overridePerCommandWait")).toInt(-1);
    if (override_per_command_wait >= 0) per_command_wait = override_per_command_wait;

    if(per_command_wait > 0)
    {
        QThread::msleep(per_command_wait);
    }
}

void OMVSerialThreadWorker::command(const OMVV1Command &command)
{
    QJsonObject obj = m_firmwareSettings.object().value(QStringLiteral("protocol")).toObject().
                                                  value(QStringLiteral("v1")).toObject();

    if(command.m_data.isEmpty())
    {
        if(!command.m_responseLen) // close
        {
            if(m_port)
            {
                delete m_port;
                m_port = Q_NULLPTR;
            }

            emit commandResult(OMVV1CommandResult(true, QByteArray()));
        }
        else if(m_port) // learn
        {
            learnMTU();
        }
        else
        {
            emit commandResult(OMVV1CommandResult(false, QByteArray()));
        }
    }
    else if(m_port)
    {
        if (command.m_readFlushBeforeCommnad)
        {
            drainBeforeCommand(command, obj);
        }

        // The camera is known to be in V2 mode: don't write the probe (the V1 half
        // is pointless and the camera is busy sending), just report what a V2
        // camera answers - the sync word - to whichever probe part expects a
        // response. Split probes skip every part; only the last expects data.
        if(command.m_protocolProbe && m_probeSawV2)
        {
            answerProbeAsV2(command);
            return;
        }

        int write_timeout = WRITE_TIMEOUT;
        int override_write_timeout = obj.value(QStringLiteral("overrideWriteTimeout")).toInt(-1);
        if (override_write_timeout >= 0) write_timeout = override_write_timeout;

        // v1 debug logging (all on this serial thread, so it stays in wire order).
        const int dbgLevel = s_debugLevel.loadRelaxed();
        const int dbgOp = ((command.m_data.size() >= 2) && (quint8(command.m_data.at(0)) == __USBDBG_CMD))
                          ? quint8(command.m_data.at(1)) : -1;
        const bool dbgChunk = (dbgOp == __USBDBG_FRAME_DUMP) || (dbgOp == __USBDBG_TX_BUF) || (dbgOp == __USBDBG_PROFILE_DUMP);
        const bool dbgLog = (dbgLevel >= 1) && ((!dbgChunk) || (dbgLevel >= 2)); // chunk-dump packets are level 2+

        if(dbgLog)
        {
            logSend(command, dbgOp, dbgLevel);
        }

        write(command.m_data, command.m_startWait, command.m_endWait, write_timeout);

        if((!m_port) || (!command.m_responseLen))
        {
            emit commandResult(OMVV1CommandResult(m_port, QByteArray()));
        }
        else
        {
            readResponse(command, obj, dbgLog, dbgLevel);
        }
    }
    else
    {
        emit commandResult(OMVV1CommandResult(false, QByteArray()));
    }

    if (command.m_perCommandWait) {
        waitAfterCommand(obj);
    }
}

} // namespace session
} // namespace omv
