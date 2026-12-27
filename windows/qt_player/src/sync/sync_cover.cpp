#include "dusktune/sync/sync_cover.hpp"

#include <QBuffer>
#include <QImage>
#include <QImageReader>
#include <QPainter>

namespace dusktune::sync {

namespace {

constexpr int kMaxSentSide = 512;
constexpr int kMaxShownSide = 1024;
constexpr qsizetype kMaxBytes = 300 * 1024;

}

QByteArray CoverToSend(const QByteArray& image)
{
    if (image.isEmpty())
    {
        return {};
    }
    QBuffer in;
    in.setData(image);
    in.open(QIODevice::ReadOnly);
    QImageReader reader(&in);
    reader.setAutoTransform(true);
    if (const QSize size = reader.size(); size.isValid() && qMax(size.width(), size.height()) > kMaxSentSide)
    {
        reader.setScaledSize(size.scaled(kMaxSentSide, kMaxSentSide, Qt::KeepAspectRatio).expandedTo(QSize(1, 1)));
    }
    QImage cover = reader.read();
    if (cover.isNull())
    {
        return {};
    }
    if (qMax(cover.width(), cover.height()) > kMaxSentSide)
    {
        cover = cover.scaled(kMaxSentSide, kMaxSentSide, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    if (cover.hasAlphaChannel())
    {
        QImage flat(cover.size(), QImage::Format_RGB32); // JPEG has no transparency
        flat.fill(Qt::white);
        QPainter(&flat).drawImage(0, 0, cover);
        cover = flat;
    }
    for (int quality : {88, 75, 55, 35})
    {
        QByteArray jpeg;
        QBuffer out(&jpeg);
        out.open(QIODevice::WriteOnly);
        if (cover.save(&out, "JPEG", quality) && jpeg.size() <= kMaxBytes)
        {
            return jpeg;
        }
    }
    return {};
}

QByteArray ReadSentCover(const QString& base64)
{
    if (base64.isEmpty() || base64.size() > kMaxBytes * 4 / 3 + 4)
    {
        return {};
    }
    const auto decoded = QByteArray::fromBase64Encoding(base64.toLatin1(), QByteArray::Base64Encoding | QByteArray::AbortOnBase64DecodingErrors);
    if (!decoded)
    {
        return {};
    }
    const QSize size = JpegSize(*decoded);
    const bool fine = size.width() > 0 && size.height() > 0 && size.width() <= kMaxShownSide && size.height() <= kMaxShownSide;
    return fine ? *decoded : QByteArray();
}

QSize JpegSize(const QByteArray& data)
{
    const auto at = [&data](qsizetype i) { return static_cast<int>(static_cast<uchar>(data[i])); };
    if (data.size() < 4 || at(0) != 0xff || at(1) != 0xd8)
    {
        return {};
    }
    qsizetype i = 2;
    while (i + 9 <= data.size())
    {
        if (at(i) != 0xff)
        {
            return {};
        }
        const int marker = at(i + 1);
        if (marker == 0xff)
        {
            ++i; // padding
        }
        else if (marker >= 0xc0 && marker <= 0xcf && marker != 0xc4 && marker != 0xc8 && marker != 0xcc) // start of frame, all kinds
        {
            return QSize(at(i + 7) << 8 | at(i + 8), at(i + 5) << 8 | at(i + 6));
        }
        else if (marker == 0x01 || (marker >= 0xd0 && marker <= 0xd7))
        {
            i += 2; // these have no length
        }
        else if (marker == 0x00 || marker == 0xd9 || marker == 0xda) // decoders read on after 0xff00: it could hide the real size
        {
            return {};
        }
        else
        {
            i += 2 + qMax(2, at(i + 2) << 8 | at(i + 3));
        }
    }
    return {};
}

}
