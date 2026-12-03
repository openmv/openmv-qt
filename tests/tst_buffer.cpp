/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2025-2026 OpenMV, LLC.
 */

#include "omv_buffer.h"

#include <QtTest/QtTest>

using namespace omv;

class TestBuffer : public QObject
{
    Q_OBJECT

private slots:
    void extendPeekConsume()
    {
        OMVRingBuffer buf(16);
        QCOMPARE(buf.length(), 0);
        QVERIFY(buf.extend(QByteArray("hello")));
        QCOMPARE(buf.length(), 5);
        QCOMPARE(buf.peek(5).toByteArray(), QByteArray("hello"));
        QCOMPARE(buf.length(), 5); // peek doesn't consume
        buf.consume(2);
        QCOMPARE(buf.peek(3).toByteArray(), QByteArray("llo"));
        QCOMPARE(buf.read(3).toByteArray(), QByteArray("llo"));
        QCOMPARE(buf.length(), 0);
    }

    void rejectsOverflow()
    {
        OMVRingBuffer buf(8);
        QVERIFY(buf.extend(QByteArray("12345678")));
        QVERIFY(!buf.extend(QByteArray("9")));
        QCOMPARE(buf.length(), 8);
    }

    void peekBeyondLengthIsEmpty()
    {
        OMVRingBuffer buf(8);
        buf.extend(QByteArray("abc"));
        QVERIFY(buf.peek(4).isEmpty());
        QVERIFY(buf.read(4).isEmpty());
        QCOMPARE(buf.length(), 3); // a failed read consumes nothing
        QVERIFY(buf.read(0).isEmpty());
    }

    void consumeClampsToLength()
    {
        OMVRingBuffer buf(8);
        buf.extend(QByteArray("abc"));
        buf.consume(100);
        QCOMPARE(buf.length(), 0);
    }

    // Data that wraps past the end of the storage is returned contiguously.
    void wrapAround()
    {
        OMVRingBuffer buf(8);
        buf.extend(QByteArray("123456"));
        buf.consume(5);                       // start at index 5
        QVERIFY(buf.extend(QByteArray("ABCDE"))); // writes 5,6,7 then wraps to 0,1
        QCOMPARE(buf.length(), 6);
        QCOMPARE(buf.peek(6).toByteArray(), QByteArray("6ABCDE"));
        QCOMPARE(buf.read(6).toByteArray(), QByteArray("6ABCDE"));
    }

    void peek16()
    {
        OMVRingBuffer buf(4);
        quint16 v = 0;
        QVERIFY(!buf.peek16(v));
        buf.extend(QByteArray("\xAA\xD5", 2));
        QVERIFY(buf.peek16(v));
        QCOMPARE(v, quint16(0xD5AA)); // little-endian

        // A 16-bit value split across the wrap point.
        OMVRingBuffer wrap(4);
        wrap.extend(QByteArray("xyz"));
        wrap.consume(3);                       // start at index 3
        wrap.extend(QByteArray("\x34\x12", 2)); // index 3, then 0
        QVERIFY(wrap.peek16(v));
        QCOMPARE(v, quint16(0x1234));
    }
};

QTEST_GUILESS_MAIN(TestBuffer)
#include "tst_buffer.moc"
