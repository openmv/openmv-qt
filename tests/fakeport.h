/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2025-2026 OpenMV, LLC.
 *
 * An OMVPort that talks to a FakeDevice in memory, or to nothing at all: bytes the host writes go
 * to the device, and the device's replies are what the host reads. Tests can also push raw bytes
 * at the host (inject()) and see exactly what the host sent (sent()).
 */

#pragma once

#include "fakedevice.h"
#include "omv_port.h"

#include <QtCore/QThread>

#include <stdexcept>
#include <utility>

class FakePort : public omv::OMVPort
{
public:
    explicit FakePort(FakeDevice *device = nullptr, QObject *parent = nullptr)
        : omv::OMVPort(QStringLiteral("fake"), parent), m_device(device) {}

    // Short timeouts keep the failure-path tests fast.
    omv::OMVPortType_t portType() override { return omv::OMVPortType_Network; }
    int readTimeoutMs() override { return 300; }
    int readStallTimeoutMs() override { return 150; }
    int maxPayload() override { return m_maxPayload; }
    bool reliableTransport() override { return m_reliable; }

    void setReadBufferSize(qint64) override {}
    bool setBaudRate(qint32) override { return true; }
    bool open(QIODevice::OpenMode) override { m_open = true; return true; }
    bool isOpen() override { return m_open; }
    bool flush() override
    {
        if (m_throwOnFlush) {
            throw std::runtime_error("port exploded");
        }
        return true;
    }
    QString errorString() override { return QStringLiteral("fake port"); }
    void clearError() override {}

    QByteArray readAll() override { return std::exchange(m_rx, QByteArray()); }

    qint64 write(const char *data, qint64 maxSize) override
    {
        if (m_writeFails) {
            return -1;
        }
        if (m_throwOnWrite == 1) {
            throw std::runtime_error("port exploded");
        } else if (m_throwOnWrite == 2) {
            throw 42; // not even an exception
        }
        if (m_zeroWrites > 0) {
            --m_zeroWrites;
            return 0;
        }
        // Optionally accept only part of the write, as a full OS buffer would.
        const qint64 n = (m_shortWrites > 0) ? qMin<qint64>(maxSize, 3) : maxSize;
        if (m_shortWrites > 0) {
            --m_shortWrites;
        }
        m_tx.append(data, n);
        if (m_device) {
            m_rx.append(m_device->feed(QByteArrayView(data, n)));
        }
        return n;
    }

    qint64 bytesAvailable() override { return m_rx.size(); }
    qint64 bytesToWrite() override
    {
        if (m_drainAfter > 0) {
            --m_drainAfter;
            return 1;
        }
        return m_stuck ? 1 : 0;
    }

    bool waitForReadyRead(int msecs) override
    {
        if (m_rx.isEmpty()) {
            QThread::msleep(qMin(msecs, 1));
        }
        return !m_rx.isEmpty();
    }

    bool waitForBytesWritten(int) override { return true; }
    bool setDataTerminalReady(bool) override { return true; }
    bool setRequestToSend(bool) override { return true; }

    void inject(const QByteArray &bytes) { m_rx.append(bytes); }
    QByteArray sent() const { return m_tx; }
    void clearSent() { m_tx.clear(); }
    void close() { m_open = false; }
    void setMaxPayload(int n) { m_maxPayload = n; }
    void failWrites(bool on) { m_writeFails = on; }
    void shortWrites(int n) { m_shortWrites = n; }
    void setReliable(bool on) { m_reliable = on; } // unreliable: serial-like (keep-alives on Windows)
    void throwOnWrite(int kind) { m_throwOnWrite = kind; } // 1: std::runtime_error, 2: an int
    void throwOnFlush(bool on) { m_throwOnFlush = on; }
    void zeroWrites(int n) { m_zeroWrites = n; }            // accept nothing, as a full buffer would
    void stuck(bool on) { m_stuck = on; }                    // written bytes never drain
    void drainAfter(int n) { m_drainAfter = n; }             // ...or drain after n looks

private:
    FakeDevice *m_device;
    QByteArray m_rx;
    QByteArray m_tx;
    bool m_open = true;
    bool m_writeFails = false;
    int m_shortWrites = 0;
    int m_maxPayload = 4096;
    bool m_reliable = true;
    int m_throwOnWrite = 0;
    bool m_throwOnFlush = false;
    int m_zeroWrites = 0;
    bool m_stuck = false;
    int m_drainAfter = 0;
};
