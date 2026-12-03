/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2025-2026 OpenMV, LLC.
 */

#include "omv_crc.h"

#include <QtTest/QtTest>

using namespace omv;

class TestCrc : public QObject
{
    Q_OBJECT

private slots:
    // Known answers from the openmv Python package, an independent implementation of the same
    // CRCs (CRC-16 polynomial 0xF94F, CRC-32 polynomial 0xFA567D89, no final XOR).
    void knownAnswers_data()
    {
        QTest::addColumn<QByteArray>("data");
        QTest::addColumn<uint>("crc16");
        QTest::addColumn<uint>("crc32");

        QByteArray all;
        for (int i = 0; i < 256; ++i) {
            all.append(char(i));
        }

        QTest::newRow("empty") << QByteArray() << 0xFFFFu << 0xFFFFFFFFu;
        QTest::newRow("check") << QByteArray("123456789") << 0xE541u << 0x41B403D3u;
        QTest::newRow("all bytes") << all << 0x0123u << 0x7EC834A3u;
        QTest::newRow("header") << QByteArray("\xAA\xD5\x00\x00\x00\x00\x00\x00", 8)
                                << 0xACB0u << 0x894AAA89u;
    }

    void knownAnswers()
    {
        QFETCH(QByteArray, data);
        QFETCH(uint, crc16);
        QFETCH(uint, crc32);

        QCOMPARE(uint(omv::crc16(data)), crc16);
        QCOMPARE(uint(omv::crc32(data)), crc32);
        QCOMPARE(uint(omv::crc16(QByteArrayView(data))), crc16);
        QCOMPARE(uint(omv::crc32(QByteArrayView(data))), crc32);
    }

    // With no final XOR, a CRC can be carried across chunks by passing it as the initial value.
    void chaining()
    {
        const QByteArray a("Open"), b("MV Cam");
        QCOMPARE(omv::crc16(b, omv::crc16(a)), omv::crc16(a + b));
        QCOMPARE(omv::crc32(b, omv::crc32(a)), omv::crc32(a + b));
    }

    void detectsSingleBitErrors()
    {
        QByteArray data("The quick brown fox");
        const uint16_t c16 = omv::crc16(data);
        const uint32_t c32 = omv::crc32(data);
        for (int bit = 0; bit < data.size() * 8; ++bit) {
            QByteArray flipped = data;
            flipped[bit / 8] = char(flipped[bit / 8] ^ (1 << (bit % 8)));
            QVERIFY(omv::crc16(flipped) != c16);
            QVERIFY(omv::crc32(flipped) != c32);
        }
    }
};

QTEST_GUILESS_MAIN(TestCrc)
#include "tst_crc.moc"
