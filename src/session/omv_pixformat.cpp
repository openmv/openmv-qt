/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2023-2026 OpenMV, LLC.
 *
 * Decoding a frame, in the old bits-per-pixel coding or the PIXFORMAT_* coding, to an image.
 */

#include "omv_session.h"
#include "omv_constants.h"

#include "omv_crc.h"
#include "omv_session_p.h"

namespace OpenMV {
namespace Internal {

static QByteArray byteSwap(QByteArray buffer, bool ok)
{
    if(ok)
    {
        for(int i = 0, j = (buffer.size() / 2) * 2; i < j; i += 2)
        {
            char temp = buffer.data()[i];
            buffer.data()[i] = buffer.data()[i+1];
            buffer.data()[i+1] = temp;
        }
    }

    return buffer;
}

int getImageSize(int w, int h, int bpp, bool newPixformat, int pixformat)
{
    if(newPixformat)
    {
        switch(pixformat)
        {
            case PIXFORMAT_BINARY:
            {
                return ((w + 31) / 32) * 4 * h;
            }
            case PIXFORMAT_GRAYSCALE:
            case PIXFORMAT_BAYER_ANY: // re-use
            {
                return w * h * 1;
            }
            case PIXFORMAT_RGB565:
            case PIXFORMAT_YUV_ANY: // re-use
            {
                return w * h * 2;
            }
            case PIXFORMAT_COMPRESSED_ANY:
            {
                switch(bpp)
                {
                    case PIXFORMAT_BPP_BINARY:
                    {
                        return ((w + 31) / 32) * 4 * h;
                    }
                    case PIXFORMAT_BPP_GRAY8:
                    {
                        return w * h * 1;
                    }
                    case PIXFORMAT_BPP_RGB565:
                    {
                        return w * h * 2;
                    }
                    default:
                    {
                        return bpp;
                    }
                }
            }
            default:
            {
                return int();
            }
        }
    }
    else
    {
        return OLD_IS_JPG(bpp) ? bpp :
            (OLD_IS_BAYER(bpp) ? (w * h) :
                ((OLD_IS_RGB(bpp) || OLD_IS_GS(bpp)) ? (w * h * bpp) :
                    (OLD_IS_BINARY(bpp) ? (((w + 31) / 32) * 4 * h) : int())));
    }
}

QPixmap getImageFromData(QByteArray data, int w, int h, int bpp, bool rgb565ByteReversed, bool newPixformat, int pixformat)
{
    QPixmap pixmap;

    if(newPixformat)
    {
        switch(pixformat)
        {
            case PIXFORMAT_BINARY:
            {
                pixmap = QPixmap::fromImage(QImage(reinterpret_cast<const uchar *>(data.constData()), w, h, ((w + 31) / 32) * 4, QImage::Format_MonoLSB));
                break;
            }
            case PIXFORMAT_GRAYSCALE:
            {
                pixmap = QPixmap::fromImage(QImage(reinterpret_cast<const uchar *>(data.constData()), w, h, w * 1, QImage::Format_Grayscale8));
                break;
            }
            case PIXFORMAT_RGB565:
            {
                pixmap = QPixmap::fromImage(QImage(reinterpret_cast<const uchar *>(byteSwap(data, rgb565ByteReversed).constData()), w, h, w * 2, QImage::Format_RGB16));
                break;
            }
            case PIXFORMAT_COMPRESSED_ANY:
            {
                switch(bpp)
                {
                    case PIXFORMAT_BPP_BINARY:
                    {
                        pixmap = QPixmap::fromImage(QImage(reinterpret_cast<const uchar *>(data.constData()), w, h, ((w + 31) / 32) * 4, QImage::Format_MonoLSB));
                        break;
                    }
                    case PIXFORMAT_BPP_GRAY8:
                    {
                        pixmap = QPixmap::fromImage(QImage(reinterpret_cast<const uchar *>(data.constData()), w, h, w * 1, QImage::Format_Grayscale8));
                        break;
                    }
                    case PIXFORMAT_BPP_RGB565:
                    {
                        pixmap = QPixmap::fromImage(QImage(reinterpret_cast<const uchar *>(byteSwap(data, rgb565ByteReversed).constData()), w, h, w * 2, QImage::Format_RGB16));
                        break;
                    }
                    default:
                    {
                        pixmap = QPixmap::fromImage(QImage::fromData(data));
                        break;
                    }
                }
            }
            default:
            {
                break;
            }
        }
    }
    else if (!OLD_IS_BAYER(bpp))
    {
        pixmap = getImageSize(w, h, bpp, false, 0) ? (QPixmap::fromImage(OLD_IS_JPG(bpp)
            ? QImage::fromData(data)
            : QImage(reinterpret_cast<const uchar *>(byteSwap(data,
                rgb565ByteReversed && OLD_IS_RGB(bpp)).constData()), w, h, OLD_IS_BINARY(bpp) ? (((w + 31) / 32) * 4) : (w * bpp),
                OLD_IS_RGB(bpp) ? QImage::Format_RGB16 : (OLD_IS_GS(bpp) ? QImage::Format_Grayscale8 : (OLD_IS_BINARY(bpp) ? QImage::Format_MonoLSB : QImage::Format_Invalid)))))
        : QPixmap();
    }

    if(pixmap.isNull() && (newPixformat ? (pixformat & PIXFORMAT_FLAGS_J) : OLD_IS_JPG(bpp)))
    {
        data = data.mid(1, data.size() - 2);

        int size = data.size();
        QByteArray temp;

        for(int i = 0, j = (size / 4) * 4; i < j; i += 4)
        {
            int x = 0;
            x |= (data.at(i + 0) & 0x3F) << 0;
            x |= (data.at(i + 1) & 0x3F) << 6;
            x |= (data.at(i + 2) & 0x3F) << 12;
            x |= (data.at(i + 3) & 0x3F) << 18;
            temp.append((x >> 0) & 0xFF);
            temp.append((x >> 8) & 0xFF);
            temp.append((x >> 16) & 0xFF);
        }

        if((size % 4) == 3) // 2 bytes -> 16-bits -> 24-bits sent
        {
            int x = 0;
            x |= (data.at(size - 3) & 0x3F) << 0;
            x |= (data.at(size - 2) & 0x3F) << 6;
            x |= (data.at(size - 1) & 0x0F) << 12;
            temp.append((x >> 0) & 0xFF);
            temp.append((x >> 8) & 0xFF);
        }

        if((size % 4) == 2) // 1 byte -> 8-bits -> 16-bits sent
        {
            int x = 0;
            x |= (data.at(size - 2) & 0x3F) << 0;
            x |= (data.at(size - 1) & 0x03) << 6;
            temp.append((x >> 0) & 0xFF);
        }

        pixmap = QPixmap::fromImage(QImage::fromData(temp));
    }

    return pixmap;
}

} // namespace Internal
} // namespace OpenMV
