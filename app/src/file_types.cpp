#include "file_types.hpp"
#include "icons.hpp"

#include <QFontMetricsF>
#include <QPainter>

#include <algorithm>

namespace clip::app {

namespace {

constexpr QRgb documents = 0xff4a5a8a, pdf = 0xffa4452f, tables = 0xff2f6b45, presentations = 0xff8a5a14, pictures = 0xff7a4f6d,
               archives = 0xff6b5b2e, media = 0xff1f6a7a, others = 0xff5b6470;

struct Group {
    QRgb band;
    const Text* words;
    QList<QLatin1StringView> extensions;
};

const QList<Group>& groups()
{
    using namespace Qt::StringLiterals;
    static const QList<Group> all{
        {documents, &text::typeWord, {"doc"_L1, "docx"_L1, "docm"_L1, "dot"_L1, "dotx"_L1}},
        {documents, &text::typeOpenText, {"odt"_L1, "ott"_L1}},
        {documents, &text::typeRtf, {"rtf"_L1}},
        {documents, &text::typeText, {"txt"_L1, "log"_L1}},
        {documents, &text::typeMarkdown, {"md"_L1}},
        {documents, &text::typeBook, {"epub"_L1, "fb2"_L1, "djvu"_L1}},
        {pdf, &text::typePdf, {"pdf"_L1}},
        {tables, &text::typeExcel, {"xls"_L1, "xlsx"_L1, "xlsm"_L1}},
        {tables, &text::typeOpenTable, {"ods"_L1}},
        {tables, &text::typeTable, {"csv"_L1, "tsv"_L1}},
        {presentations, &text::typePowerPoint, {"ppt"_L1, "pptx"_L1, "pps"_L1, "ppsx"_L1}},
        {presentations, &text::typeOpenPresentation, {"odp"_L1}},
        {pictures, &text::typeJpeg, {"jpg"_L1, "jpeg"_L1}},
        {pictures, &text::typePicture, {"png"_L1, "gif"_L1, "bmp"_L1, "webp"_L1, "svg"_L1, "tif"_L1, "tiff"_L1, "heic"_L1, "avif"_L1, "ico"_L1}},
        {archives, &text::typeArchive, {"zip"_L1, "7z"_L1, "rar"_L1, "tar"_L1, "gz"_L1, "bz2"_L1, "xz"_L1, "zst"_L1, "tgz"_L1, "iso"_L1}},
        {media, &text::typeAudio, {"mp3"_L1, "wav"_L1, "ogg"_L1, "opus"_L1, "flac"_L1, "m4a"_L1}},
        {media, &text::typeVideo, {"mp4"_L1, "mkv"_L1, "webm"_L1, "avi"_L1, "mov"_L1}},
        {others, &text::typeProgram, {"exe"_L1, "msi"_L1, "appimage"_L1, "run"_L1, "jar"_L1}},
        {others, &text::typeScript, {"sh"_L1, "py"_L1, "pl"_L1, "rb"_L1, "bat"_L1, "ps1"_L1}},
        {others, &text::typePackage, {"deb"_L1, "rpm"_L1}},
        {others, &text::typeWebPage, {"html"_L1, "htm"_L1}},
        {others, &text::typeData, {"json"_L1, "xml"_L1, "yaml"_L1, "yml"_L1, "ini"_L1, "conf"_L1}},
        {others, &text::typeShortcut, {"desktop"_L1}},
    };
    return all;
}

bool isPlain(QChar character)
{
    return character.unicode() < 128 && character.isLetterOrNumber();
}

QString readable(const QByteArray& part, qsizetype limit)
{
    const QString text = readableName(QString::fromUtf8(QByteArray::fromPercentEncoding(part)));
    return text.size() > limit ? text.left(limit) + u'…' : text;
}

} // namespace

// Each character stays at its place, so that marks for found words fit.
QString readableName(QString text)
{
    for (QChar& character : text) {
        const char16_t code = character.unicode();
        const bool isTurning = (code >= 0x202a && code <= 0x202e) || (code >= 0x2066 && code <= 0x2069);
        if (character.category() == QChar::Other_Control || code == 0x2028 || code == 0x2029 || isTurning)
            character = QChar::ReplacementCharacter;
    }
    return text;
}

FileType typeOf(const QString& name, bool isFolder)
{
    if (isFolder)
        return {&text::typeFolder, {}, {}, true};
    const FileType unknown{&text::typeFile, {}, {}, false};
    const qsizetype dot = name.lastIndexOf(u'.');
    const QString extension = name.sliced(dot + 1);
    if (dot < 1 || extension.isEmpty() || !std::ranges::all_of(extension, isPlain))
        return unknown;
    for (const Group& group : groups()) {
        if (group.extensions.contains(extension.toLower()))
            return {group.words, extension.toUpper(), QColor(group.band), false};
    }
    return extension.size() > 5 ? unknown : FileType{&text::typeOther, extension.toUpper(), QColor(others), false};
}

QString wordsOf(const FileType& type, const Wording& wording)
{
    const QString words = wording(*type.words);
    return words.contains(u"%1") ? wording(*type.words, type.letters) : words;
}

QList<QColor> bandColours()
{
    QList<QColor> colours;
    for (const Group& group : groups()) {
        if (!colours.contains(QColor(group.band)))
            colours << QColor(group.band);
    }
    return colours;
}

void drawFileType(QPainter& painter, const QRectF& area, const FileType& type, const QFont& font)
{
    if (type.isFolder || type.letters.isEmpty()) {
        drawShape(painter, area, type.isFolder ? QStringLiteral("shape-folder") : QStringLiteral("shape-sheet-plain"));
        return;
    }
    drawShape(painter, area, QStringLiteral("shape-sheet"));
    painter.save();
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    const double unit = area.width() / 48;
    const QRectF band(area.left(), area.top() + 34 * unit, area.width(), 17 * unit);
    painter.setPen(Qt::NoPen);
    painter.setBrush(type.band);
    painter.drawRoundedRect(band, 3 * unit, 3 * unit);
    QFont ofLetters = font;
    ofLetters.setPixelSize(std::max(qRound(13 * unit), 1));
    ofLetters.setWeight(QFont::Bold);
    const double width = QFontMetricsF(ofLetters).horizontalAdvance(type.letters);
    const double narrowed = std::min(1.0, (band.width() - 6 * unit) / width);
    painter.setFont(ofLetters);
    painter.setPen(Qt::white);
    painter.translate(band.center());
    painter.scale(narrowed, 1);
    painter.drawText(QRectF(-width, -band.height() / 2, 2 * width, band.height()), Qt::AlignCenter | Qt::TextSingleLine | Qt::TextDontClip,
                     type.letters);
    painter.restore();
}

void drawFiles(QPainter& painter, QPointF centre, double sheetWidth, const QList<DrawnFile>& files, const QFont& font)
{
    const auto draw = [&](const DrawnFile& file, QRectF place) {
        if (file.type.isFolder) { // as wide as a sheet is, in proportion
            const QSizeF size = QSizeF(38, 32) * (place.width() / 34);
            place = QRectF(place.center() - QPointF(size.width(), size.height()) / 2, size);
        }
        painter.setOpacity(file.isGone ? 0.55 : 1);
        drawFileType(painter, place, file.type, font);
        painter.setOpacity(1);
    };
    if (files.size() == 1) {
        const QSizeF size(sheetWidth, sheetWidth * 1.25);
        draw(files[0], QRectF(centre - QPointF(size.width(), size.height()) / 2, size));
        return;
    }
    const double width = sheetWidth * 28 / 34, height = width * 1.25, further = width / 2, lower = width / 4;
    const QRectF both(centre - QPointF(width + further, height + lower) / 2, QSizeF(width + further, height + lower));
    if (files.size() > 1)
        draw(files[1], QRectF(both.left() + further, both.top(), width, height));
    if (!files.isEmpty())
        draw(files[0], QRectF(both.left(), both.top() + lower, width, height));
}

FilePlace placeOf(QByteArray uri)
{
    // Split before decoding, because a name may hold an encoded slash.
    if (uri.startsWith("file:///"))
        uri.remove(0, 7);
    while (uri.size() > 1 && uri.endsWith('/'))
        uri.chop(1);
    const qsizetype slash = uri.lastIndexOf('/');
    if (slash < 0 || slash + 1 == uri.size())
        return {readable(uri, 255), {}};
    return {readable(uri.sliced(slash + 1), 255), readable(uri.first(std::max<qsizetype>(slash, 1)), 1'000)};
}

} // namespace clip::app
