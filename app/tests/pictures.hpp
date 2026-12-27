#pragma once

#include <QBuffer>
#include <QImage>
#include <QImageWriter>
#include <QtEndian>

namespace clip::test {

// With all zeros inside.
template <std::size_t size>
QByteArray bytesOf(const char (&text)[size]) { return QByteArray(text, size - 1); }

inline QByteArray encoded(const QImage& image, const char* format, bool isProgressive = false)
{
    QByteArray data;
    QBuffer buffer(&data);
    QImageWriter writer(&buffer, format);
    writer.setProgressiveScanWrite(isProgressive);
    if (!writer.write(image))
        qFatal("no %s picture could be made", format);
    return data;
}

inline QImage filled(QSize size, const QColor& colour, QImage::Format format = QImage::Format_RGB32)
{
    QImage image(size, format);
    image.fill(colour);
    return image;
}

inline QByteArray pngOf(QSize size, const QColor& colour = Qt::red) { return encoded(filled(size, colour), "png"); }

// A PNG that claims this size and has a right checksum, but hardly any pixels.
inline QByteArray pngClaiming(quint32 width, quint32 height)
{
    QByteArray data = pngOf({1, 1});
    qToBigEndian(width, data.data() + 16);
    qToBigEndian(height, data.data() + 20);
    quint32 sum = 0xffffffff;
    for (const char byte : data.sliced(12, 17)) {
        sum ^= static_cast<quint8>(byte);
        for (int bit = 0; bit < 8; ++bit)
            sum = (sum >> 1) ^ (sum & 1 ? 0xedb88320 : 0);
    }
    qToBigEndian(~sum, data.data() + 29);
    return data;
}

// A small file that holds its last pass over the picture again and again.
inline QByteArray jpegOfManyPasses(QSize size, int passes)
{
    const QByteArray data = encoded(filled(size, Qt::gray, QImage::Format_Grayscale8), "jpg", true);
    const qsizetype last = data.lastIndexOf("\xff\xda"), end = data.lastIndexOf("\xff\xd9");
    return data.first(end) + data.sliced(last, end - last).repeated(passes) + "\xff\xd9";
}

// With the mark of a camera that was held upright: to be turned by 90 degrees.
inline QByteArray turnedJpeg(QSize size)
{
    const QByteArray mark = bytesOf("\xff\xe1\x00\x22" "Exif\0\0" "II\x2a\0\x08\0\0\0" "\x01\0" "\x12\x01\x03\0\x01\0\0\0\x06\0\0\0" "\0\0\0\0");
    return encoded(filled(size, Qt::blue), "jpg").insert(2, mark);
}

// The beginning of a WebP picture, with its size.
inline QByteArray webp()
{
    return bytesOf("RIFF\x1a\0\0\0WEBPVP8L\x0d\0\0\0\x2f\0\0\0\x10\x07\x10\x11\x11\x88\x88\xfe\x07\0");
}

} // namespace clip::test
