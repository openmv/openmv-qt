/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2025-2026 OpenMV, LLC.
 *
 * The session's frame decoding: sizes and images for the old bits-per-pixel coding and for the
 * PIXFORMAT_* coding, and the fallback for JPEG data sent six bits to a character.
 */

#include "omv_pixformat.h"

#include <QtCore/QBuffer>
#include <QtGui/QImage>
#include <QtGui/QPixmap>
#include <QtTest/QtTest>

using namespace omv::session;

namespace {

QByteArray jpeg(int w, int h)
{
    QImage img(w, h, QImage::Format_RGB32);
    img.fill(Qt::blue);
    QByteArray bytes;
    QBuffer buf(&bytes);
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, "JPG");
    return bytes;
}

// Bytes as the camera sends a JPEG through a text channel: three bytes to four characters, six
// bits each (made printable with 0x40), between a start and an end character.
QByteArray sixBit(const QByteArray &bytes)
{
    QByteArray out(1, '\xFE');
    qsizetype i = 0;
    for (; i + 3 <= bytes.size(); i += 3) {
        const int x = uint8_t(bytes.at(i)) | (uint8_t(bytes.at(i + 1)) << 8) | (uint8_t(bytes.at(i + 2)) << 16);
        for (int shift = 0; shift < 24; shift += 6) {
            out.append(char(0x40 | ((x >> shift) & 0x3F)));
        }
    }
    const qsizetype left = bytes.size() - i;
    if (left == 2) {
        const int x = uint8_t(bytes.at(i)) | (uint8_t(bytes.at(i + 1)) << 8);
        for (int shift = 0; shift < 18; shift += 6) {
            out.append(char(0x40 | ((x >> shift) & 0x3F)));
        }
    } else if (left == 1) {
        const int x = uint8_t(bytes.at(i));
        out.append(char(0x40 | (x & 0x3F)));
        out.append(char(0x40 | ((x >> 6) & 0x3F)));
    }
    out.append('\xFE');
    return out;
}

} // namespace

class TestPixformat : public QObject
{
    Q_OBJECT

private slots:
    void sizesInTheNewCoding()
    {
        // 40 wide packs to two 32-bit words a row.
        QCOMPARE(getImageSize(40, 3, 0, true, PIXFORMAT_BINARY), 2 * 4 * 3);
        QCOMPARE(getImageSize(40, 3, 0, true, PIXFORMAT_GRAYSCALE), 120);
        for (int bayer : {PIXFORMAT_BAYER_BGGR, PIXFORMAT_BAYER_GBRG, PIXFORMAT_BAYER_GRBG, PIXFORMAT_BAYER_RGGB}) {
            QCOMPARE(getImageSize(40, 3, 0, true, bayer), 120);
        }
        QCOMPARE(getImageSize(40, 3, 0, true, PIXFORMAT_RGB565), 240);
        QCOMPARE(getImageSize(40, 3, 0, true, PIXFORMAT_YUV422), 240);
        QCOMPARE(getImageSize(40, 3, 0, true, PIXFORMAT_YVU422), 240);

        // Compressed: bpp is the size in bytes -- except 0, 1 and 2, which mean an uncompressed
        // binary, grayscale or RGB565 frame.
        for (int compressed : {PIXFORMAT_JPEG, PIXFORMAT_PNG}) {
            QCOMPARE(getImageSize(40, 3, 5000, true, compressed), 5000);
            QCOMPARE(getImageSize(40, 3, PIXFORMAT_BPP_BINARY, true, compressed), 24);
            QCOMPARE(getImageSize(40, 3, PIXFORMAT_BPP_GRAY8, true, compressed), 120);
            QCOMPARE(getImageSize(40, 3, PIXFORMAT_BPP_RGB565, true, compressed), 240);
        }

        // Anything else has no size.
        QCOMPARE(getImageSize(40, 3, 0, true, PIXFORMAT_ARGB8), 0);
        QCOMPARE(getImageSize(40, 3, 0, true, PIXFORMAT_INVALID), 0);
    }

    void sizesInTheOldCoding()
    {
        QCOMPARE(getImageSize(40, 3, 0, false, 0), 24);     // binary
        QCOMPARE(getImageSize(40, 3, 1, false, 0), 120);    // grayscale
        QCOMPARE(getImageSize(40, 3, 2, false, 0), 240);    // RGB565
        QCOMPARE(getImageSize(40, 3, 3, false, 0), 120);    // bayer
        QCOMPARE(getImageSize(40, 3, 5000, false, 0), 5000); // JPEG: its size
        QCOMPARE(getImageSize(40, 3, -1, false, 0), 0);
    }

    void imagesInTheNewCoding()
    {
        QCOMPARE(getImageFromData(QByteArray(24, '\xFF'), 40, 3, 0, false, true, PIXFORMAT_BINARY).size(), QSize(40, 3));
        QCOMPARE(getImageFromData(QByteArray(120, '\x40'), 40, 3, 0, false, true, PIXFORMAT_GRAYSCALE).size(), QSize(40, 3));

        // RGB565 pure red is F8 00 as the camera sends it, byte-reversed; 00 F8 otherwise.
        const QImage reversed = getImageFromData(QByteArray::fromHex("f800").repeated(4), 2, 2, 0, true, true,
                                                 PIXFORMAT_RGB565).toImage();
        QCOMPARE(reversed.pixelColor(0, 0), QColor(255, 0, 0));
        const QImage straight = getImageFromData(QByteArray::fromHex("00f8").repeated(4), 2, 2, 0, false, true,
                                                 PIXFORMAT_RGB565).toImage();
        QCOMPARE(straight.pixelColor(1, 1), QColor(255, 0, 0));

        // Compressed formats: a JPEG, and the uncompressed frames their small bpp values mean.
        const QByteArray j = jpeg(16, 8);
        QCOMPARE(getImageFromData(j, 16, 8, int(j.size()), false, true, PIXFORMAT_JPEG).size(), QSize(16, 8));
        QCOMPARE(getImageFromData(QByteArray(24, '\xFF'), 40, 3, PIXFORMAT_BPP_BINARY, false, true, PIXFORMAT_JPEG).size(),
                 QSize(40, 3));
        QCOMPARE(getImageFromData(QByteArray(120, '\x40'), 40, 3, PIXFORMAT_BPP_GRAY8, false, true, PIXFORMAT_JPEG).size(),
                 QSize(40, 3));
        QCOMPARE(getImageFromData(QByteArray::fromHex("f800").repeated(4), 2, 2, PIXFORMAT_BPP_RGB565, true, true,
                                  PIXFORMAT_PNG).toImage().pixelColor(0, 0), QColor(255, 0, 0));

        // Formats with no decoder here give no image.
        QVERIFY(getImageFromData(QByteArray(120, '\x40'), 40, 3, 0, false, true, PIXFORMAT_BAYER_BGGR).isNull());
        QVERIFY(getImageFromData(QByteArray(480, '\x40'), 40, 3, 0, false, true, PIXFORMAT_ARGB8).isNull());
    }

    void imagesInTheOldCoding()
    {
        QCOMPARE(getImageFromData(QByteArray(24, '\xFF'), 40, 3, 0, false, false, 0).size(), QSize(40, 3));
        QCOMPARE(getImageFromData(QByteArray(120, '\x40'), 40, 3, 1, false, false, 0).size(), QSize(40, 3));
        QCOMPARE(getImageFromData(QByteArray::fromHex("f800").repeated(4), 2, 2, 2, true, false, 0)
                     .toImage().pixelColor(0, 0), QColor(255, 0, 0));
        const QByteArray j = jpeg(16, 8);
        QCOMPARE(getImageFromData(j, 16, 8, int(j.size()), false, false, 0).size(), QSize(16, 8));

        QVERIFY(getImageFromData(QByteArray(120, '\x40'), 40, 3, 3, false, false, 0).isNull()); // bayer
        QVERIFY(getImageFromData(QByteArray(), 40, 3, -1, false, false, 0).isNull());           // no size
    }

    // Compressed data that isn't an image as it stands is tried as six-bits-to-a-character text.
    void sixBitJpegFallback_data()
    {
        QTest::addColumn<int>("padding"); // bytes added to the JPEG, to end on each remainder
        QTest::newRow("whole groups") << 0;
        QTest::newRow("one byte over") << 1;
        QTest::newRow("two bytes over") << 2;
    }

    void sixBitJpegFallback()
    {
        QFETCH(int, padding);
        QByteArray j = jpeg(16, 8);
        j.append(QByteArray((3 - (j.size() % 3)) % 3, '\0')); // to a multiple of three...
        j.append(QByteArray(padding, '\0'));                  // ...then over by `padding`
        const QByteArray text = sixBit(j);

        QCOMPARE(getImageFromData(text, 16, 8, int(text.size()), false, true, PIXFORMAT_JPEG).size(), QSize(16, 8));
        QCOMPARE(getImageFromData(text, 16, 8, int(text.size()), false, false, 0).size(), QSize(16, 8));
    }

    void garbageIsNoImage()
    {
        const QByteArray garbage(100, 'x');
        QVERIFY(getImageFromData(garbage, 16, 8, 100, false, true, PIXFORMAT_JPEG).isNull());
        QVERIFY(getImageFromData(garbage, 16, 8, 100, false, false, 0).isNull());
    }
};

QTEST_MAIN(TestPixformat)
#include "tst_pixformat.moc"
