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

// A part of a PNG with its length and its checksum.
inline QByteArray pngPart(const QByteArray& name, const QByteArray& contents)
{
    quint32 sum = 0xffffffff;
    for (const char byte : name + contents) {
        sum ^= static_cast<quint8>(byte);
        for (int bit = 0; bit < 8; ++bit)
            sum = (sum >> 1) ^ (sum & 1 ? 0xedb88320 : 0);
    }
    QByteArray length(4, 0), end(4, 0);
    qToBigEndian(static_cast<quint32>(contents.size()), length.data());
    qToBigEndian(~sum, end.data());
    return length + name + contents + end;
}

constexpr int pngBegin = 8, pngHeader = 25; // the signature, and the first part behind it

// A PNG that claims this size and has a right checksum, but hardly any pixels.
inline QByteArray pngClaiming(quint32 width, quint32 height)
{
    QByteArray data = pngOf({1, 1}), header = data.sliced(pngBegin + 8, 13);
    qToBigEndian(width, header.data());
    qToBigEndian(height, header.data() + 4);
    return data.replace(pngBegin, pngHeader, pngPart("IHDR", header));
}

// A small file with many texts that take almost 8 MB each when they are unpacked.
inline QByteArray pngWithHugeTexts(QSize size, int count)
{
    const QByteArray text = pngPart("zTXt", bytesOf("a\0\0") + qCompress(QByteArray(7'900'000, 'x'), 9).sliced(4));
    return pngOf(size).insert(pngBegin + pngHeader, text.repeated(count));
}

// Its header says that the pixels begin far behind the end.
inline QByteArray bmpWithPixelsAt(quint32 place)
{
    QByteArray data = encoded(filled({9, 9}, Qt::red), "bmp");
    qToLittleEndian(place, data.data() + 10);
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
