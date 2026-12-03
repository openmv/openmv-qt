/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2025-2026 OpenMV, LLC.
 */

#include "testlog.h"
#include "omv_image.h"

#include <QtCore/QBuffer>
#include <QtGui/QImage>
#include <QtTest/QtTest>

using namespace omv;

namespace {

QByteArray encode(const QImage &img, const char *format)
{
    QByteArray bytes;
    QBuffer buf(&bytes);
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, format);
    return bytes;
}

QImage solid(int w, int h, QColor c)
{
    QImage img(w, h, QImage::Format_RGB32);
    img.fill(c);
    return img;
}

} // namespace

class TestImage : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase() { enableTestLogging(); }

    // A corrupt frame header's size never reaches the arithmetic.
    void outOfRangeSizes()
    {
        const QByteArray data(16, '\0');
        QVERIFY(convert_to_rgb888(data, -4, 4, PIXFORMAT_GRAYSCALE).isNull());
        QVERIFY(convert_to_rgb888(data, 4, -4, PIXFORMAT_GRAYSCALE).isNull());
        QVERIFY(convert_to_rgb888(data, kMaxDimension + 1, 1, PIXFORMAT_GRAYSCALE).isNull());
        QVERIFY(convert_to_rgb888(data, 1, kMaxDimension + 1, PIXFORMAT_GRAYSCALE).isNull());
    }

    // Without somewhere to put the format name, every format still decodes.
    void withoutAFormatName()
    {
        QVERIFY(!convert_to_rgb888(QByteArray(4, '\0'), 32, 1, PIXFORMAT_BINARY).isNull());
        QVERIFY(!convert_to_rgb888(QByteArray(4, '\0'), 2, 2, PIXFORMAT_GRAYSCALE).isNull());
        QVERIFY(!convert_to_rgb888(QByteArray(8, '\0'), 2, 2, PIXFORMAT_RGB565).isNull());
        QVERIFY(!convert_to_rgb888(QByteArray(16, '\0'), 2, 2, PIXFORMAT_ARGB8).isNull());
        QImage img(4, 2, QImage::Format_RGB32);
        img.fill(Qt::blue);
        for (const char *format : {"JPG", "PNG"}) {
            QByteArray bytes;
            QBuffer buf(&bytes);
            buf.open(QIODevice::WriteOnly);
            img.save(&buf, format);
            const uint32_t pix = QByteArray(format) == "JPG" ? PIXFORMAT_JPEG : PIXFORMAT_PNG;
            QVERIFY(!convert_to_rgb888(bytes, 4, 2, pix).isNull());
            QVERIFY(!convert_to_rgb888(bytes, 0, 2, pix).isNull()); // no size to check against
            QVERIFY(!convert_to_rgb888(bytes, 4, 0, pix).isNull());
            QVERIFY(convert_to_rgb888(bytes, 4, 3, pix).isNull());  // right width, wrong height
        }
    }

    // Zero-sized images: the sizes agree, but there is nothing to wrap.
    void emptyImagesAreNull()
    {
        for (uint32_t format : {PIXFORMAT_BINARY, PIXFORMAT_GRAYSCALE, PIXFORMAT_RGB565, PIXFORMAT_ARGB8}) {
            QVERIFY(convert_to_rgb888(QByteArray(), 0, 0, format).isNull());
        }
    }

    void grayscale()
    {
        const QByteArray px("\x00\x40\x80\xFF\x10\x20\x30\x40", 8); // 4x2
        QString fmt;
        const QImage img = convert_to_rgb888(px, 4, 2, PIXFORMAT_GRAYSCALE, &fmt);
        QCOMPARE(fmt, QStringLiteral("GRAY"));
        QCOMPARE(img.size(), QSize(4, 2));
        QCOMPARE(qGray(img.pixel(3, 0)), 0xFF);
        QCOMPARE(qGray(img.pixel(1, 0)), 0x40);
    }

    void rgb565()
    {
        QByteArray px;
        const quint16 red = 0xF800, green = 0x07E0;
        px.append(reinterpret_cast<const char *>(&red), 2);
        px.append(reinterpret_cast<const char *>(&green), 2);
        QString fmt;
        const QImage img = convert_to_rgb888(px, 2, 1, PIXFORMAT_RGB565, &fmt);
        QCOMPARE(fmt, QStringLiteral("RGB565"));
        QCOMPARE(qRed(img.pixel(0, 0)), 255);
        QCOMPARE(qGreen(img.pixel(1, 0)), 255);
    }

    void argb8()
    {
        QByteArray px;
        const quint32 blue = 0xFF0000FF;
        px.append(reinterpret_cast<const char *>(&blue), 4);
        QString fmt;
        const QImage img = convert_to_rgb888(px, 1, 1, PIXFORMAT_ARGB8, &fmt);
        QCOMPARE(fmt, QStringLiteral("ARGB8"));
        QCOMPARE(qBlue(img.pixel(0, 0)), 255);
    }

    void binary()
    {
        // 32x1: one 32-bit word, least significant bit first.
        const QByteArray px("\x01\x00\x00\x80", 4);
        QString fmt;
        const QImage img = convert_to_rgb888(px, 32, 1, PIXFORMAT_BINARY, &fmt);
        QCOMPARE(fmt, QStringLiteral("BINARY"));
        QCOMPARE(img.size(), QSize(32, 1));
        QVERIFY(img.pixelIndex(0, 0) != img.pixelIndex(1, 0));
        QCOMPARE(img.pixelIndex(31, 0), img.pixelIndex(0, 0));
    }

    void jpeg()
    {
        const QByteArray jpg = encode(solid(16, 8, Qt::red), "JPG");
        QString fmt;
        const QImage img = convert_to_rgb888(jpg, 16, 8, PIXFORMAT_JPEG, &fmt);
        QCOMPARE(fmt, QStringLiteral("JPEG"));
        QCOMPARE(img.size(), QSize(16, 8));
        QVERIFY(qRed(img.pixel(8, 4)) > 200);

        // A width/height of 0 skips the size check.
        QCOMPARE(convert_to_rgb888(jpg, 0, 0, PIXFORMAT_JPEG).size(), QSize(16, 8));
        // A decoded size that disagrees with the header is an error.
        QVERIFY(convert_to_rgb888(jpg, 17, 8, PIXFORMAT_JPEG).isNull());
        QVERIFY(convert_to_rgb888(QByteArray("not a jpeg"), 16, 8, PIXFORMAT_JPEG).isNull());
    }

    void png()
    {
        const QByteArray png = encode(solid(4, 4, Qt::green), "PNG");
        QString fmt;
        const QImage img = convert_to_rgb888(png, 4, 4, PIXFORMAT_PNG, &fmt);
        QCOMPARE(fmt, QStringLiteral("PNG"));
        QCOMPARE(qGreen(img.pixel(1, 1)), 255);
        QCOMPARE(convert_to_rgb888(png, 0, 0, PIXFORMAT_PNG).size(), QSize(4, 4));
        QVERIFY(convert_to_rgb888(png, 5, 4, PIXFORMAT_PNG).isNull());
        QVERIFY(convert_to_rgb888(QByteArray("not a png"), 4, 4, PIXFORMAT_PNG).isNull());
    }

    void sizeMismatchesAreErrors_data()
    {
        QTest::addColumn<uint>("format");
        QTest::newRow("binary") << uint(PIXFORMAT_BINARY);
        QTest::newRow("gray") << uint(PIXFORMAT_GRAYSCALE);
        QTest::newRow("rgb565") << uint(PIXFORMAT_RGB565);
        QTest::newRow("argb8") << uint(PIXFORMAT_ARGB8);
    }

    void sizeMismatchesAreErrors()
    {
        QFETCH(uint, format);
        QVERIFY(convert_to_rgb888(QByteArray(3, '\0'), 4, 4, format).isNull());
    }

    void unknownFormat()
    {
        QString fmt;
        QVERIFY(convert_to_rgb888(QByteArray(4, '\0'), 1, 1, 0x12345678, &fmt).isNull());
        QCOMPARE(fmt, QStringLiteral("12345678"));
        QVERIFY(convert_to_rgb888(QByteArray(4, '\0'), 1, 1, 0x12345678).isNull()); // no out param
    }

    // The image owns its pixels: it outlives the bytes it was converted from.
    void imageOutlivesTheSourceBytes()
    {
        QImage img;
        {
            QByteArray px(4, char(0x80));
            img = convert_to_rgb888(px, 2, 2, PIXFORMAT_GRAYSCALE);
            px.fill(0);
        }
        QCOMPARE(qGray(img.pixel(1, 1)), 0x80);
    }

    void formatStrings()
    {
        QCOMPARE(get_format_string(PIXFORMAT_BINARY), QStringLiteral("BINARY"));
        QCOMPARE(get_format_string(PIXFORMAT_GRAYSCALE), QStringLiteral("GRAY"));
        QCOMPARE(get_format_string(PIXFORMAT_RGB565), QStringLiteral("RGB565"));
        QCOMPARE(get_format_string(PIXFORMAT_ARGB8), QStringLiteral("ARGB8"));
        QCOMPARE(get_format_string(PIXFORMAT_JPEG), QStringLiteral("JPEG"));
        QCOMPARE(get_format_string(PIXFORMAT_PNG), QStringLiteral("PNG"));
        QCOMPARE(get_format_string(0xABCD), QStringLiteral("0x0000ABCD"));
    }
};

QTEST_GUILESS_MAIN(TestImage)
#include "tst_image.moc"
