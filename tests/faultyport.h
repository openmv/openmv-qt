/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2025-2026 OpenMV, LLC.
 *
 * A port that misbehaves on request. It carries the bytes of an OMVNetworkPort (to a FakeServer)
 * and adds what a TCP socket to this machine never does: USB IDs, a baud rate that won't set, an
 * open that fails, writes that are cut short or never drain, and calls that throw.
 *
 * Installed with OMVPortFactory::setCreator(), so the session makes one wherever it would have
 * made a real port. The session makes its ports on its own thread, and more than one over a
 * test, so the faults are set through one shared, atomic block: PortFaults.
 */

#pragma once

#include "omv_port.h"

#include <atomic>
#include <stdexcept>

struct PortFaults
{
    std::atomic<int> vid{-1}, pid{-1};   // >= 0: the port has USB IDs
    std::atomic<bool> unreliable{false}; // a link that needs ACKs
    std::atomic<bool> halfDuplex{false}; // a link that can't carry events
    std::atomic<int> failBaud{0};        // this many setBaudRate() calls fail
    std::atomic<int> failOpen{0};        // this many open() calls fail
    std::atomic<int> failDtr{0};         // this many setDataTerminalReady() calls fail
    std::atomic<int> goodWrites{0};      // this many writes go through before the faults below
    std::atomic<int> shortWrites{0};     // this many writes take one byte too few
    std::atomic<int> stuckWrites{0};     // this many writes never drain
    std::atomic<int> slowDrain{0};       // bytesToWrite() says "one left" this many times
    std::atomic<bool> throwOnWrite{false};
    std::atomic<bool> throwOnRead{false};
    std::atomic<int> throwOnFlush{0};    // this many flush() calls throw
    std::atomic<bool> throwOnVidPid{false};
    std::atomic<int> made{0};            // ports made so far
    std::atomic<int> lastBaud{0};        // the last baud rate asked for

    void reset()
    {
        vid = -1; pid = -1; unreliable = false; halfDuplex = false;
        failBaud = 0; failOpen = 0; failDtr = 0;
        goodWrites = 0; shortWrites = 0; stuckWrites = 0; slowDrain = 0;
        throwOnWrite = false; throwOnRead = false; throwOnFlush = 0; throwOnVidPid = false;
        made = 0; lastBaud = 0;
    }
};

inline PortFaults &portFaults()
{
    static PortFaults faults;
    return faults;
}

class FaultyPort : public omv::OMVPort
{
public:
    explicit FaultyPort(const QString &name, QObject *parent = nullptr)
        : omv::OMVPort(name, parent), m_inner(new omv::OMVNetworkPort(name, this)), m_f(portFaults())
    {
        ++m_f.made;
    }

    // Make every port the session opens a FaultyPort (and stop doing so).
    static void install()
    {
        portFaults().reset();
        omv::OMVPortFactory::setCreator([](const QString &name, QObject *parent) -> omv::OMVPort * {
            return new FaultyPort(name, parent);
        });
    }
    static void uninstall() { omv::OMVPortFactory::setCreator(nullptr); }

    omv::OMVPortType_t portType() override { return m_inner->portType(); }
    int readTimeoutMs() override { return m_inner->readTimeoutMs(); }
    int readStallTimeoutMs() override { return m_inner->readStallTimeoutMs(); }
    int maxPayload() override { return m_inner->maxPayload(); }

    bool hasVIDPID() override
    {
        if (m_f.throwOnVidPid) {
            throw std::runtime_error("port exploded");
        }
        return (m_f.vid >= 0) && (m_f.pid >= 0);
    }
    QPair<int, int> getVIDPID() override { return QPair<int, int>(m_f.vid, m_f.pid); }
    bool reliableTransport() override { return !m_f.unreliable; }
    bool fullDuplexTransport() override { return !m_f.halfDuplex; }

    void setReadBufferSize(qint64 size) override { m_inner->setReadBufferSize(size); }
    bool setBaudRate(qint32 baudRate) override
    {
        m_f.lastBaud = baudRate;
        return !take(m_f.failBaud) && m_inner->setBaudRate(baudRate);
    }
    bool open(QIODevice::OpenMode mode) override { return !take(m_f.failOpen) && m_inner->open(mode); }
    bool isOpen() override { return m_inner->isOpen(); }
    bool flush() override
    {
        if (take(m_f.throwOnFlush)) {
            throw std::runtime_error("port exploded");
        }
        return m_inner->flush();
    }
    QString errorString() override { return m_inner->errorString(); }
    void clearError() override { m_inner->clearError(); }

    QByteArray readAll() override
    {
        if (m_f.throwOnRead) {
            throw std::runtime_error("port exploded");
        }
        return m_inner->readAll();
    }

    qint64 write(const char *data, qint64 maxSize) override
    {
        if (m_f.throwOnWrite) {
            throw std::runtime_error("port exploded");
        }
        if (take(m_f.goodWrites)) {
            return m_inner->write(data, maxSize);
        }
        if (take(m_f.shortWrites)) {
            return maxSize - 1; // nothing is sent: the caller gives the port up
        }
        if (take(m_f.stuckWrites)) {
            m_stuck = true;
            return maxSize;
        }
        return m_inner->write(data, maxSize);
    }

    qint64 bytesAvailable() override { return m_inner->bytesAvailable(); }
    qint64 bytesToWrite() override
    {
        if (m_stuck || take(m_f.slowDrain)) {
            return 1;
        }
        return m_inner->bytesToWrite();
    }

    bool waitForReadyRead(int msecs) override
    {
        if (m_f.throwOnRead) {
            throw std::runtime_error("port exploded");
        }
        return m_inner->waitForReadyRead(msecs);
    }
    bool waitForBytesWritten(int msecs) override { return m_inner->waitForBytesWritten(msecs); }
    bool setDataTerminalReady(bool set) override { return !take(m_f.failDtr) && m_inner->setDataTerminalReady(set); }
    bool setRequestToSend(bool set) override { return m_inner->setRequestToSend(set); }

private:
    // Use up one of a counted fault, if any are left.
    static bool take(std::atomic<int> &count)
    {
        int n = count.load();
        while (n > 0) {
            if (count.compare_exchange_weak(n, n - 1)) {
                return true;
            }
        }
        return false;
    }

    omv::OMVNetworkPort *m_inner;
    PortFaults &m_f;
    bool m_stuck = false;
};
