#include "file_types.hpp"
#include "printing.hpp"

#include <QApplication>
#include <QImage>
#include <QPainter>

using namespace clip::app;

namespace {

QImage drawn(const FileType& type, QSize size = {96, 120})
{
    QImage image(size, QImage::Format_RGB32);
    image.fill(QColor(255, 0, 255));
    QPainter painter(&image);
    drawFileType(painter, QRectF(QPointF(), size), type, QApplication::font());
    return image;
}

int count(const QImage& image, const QColor& colour, const QRect& area)
{
    int found = 0;
    for (int y = area.top(); y <= area.bottom(); ++y) {
        for (int x = area.left(); x <= area.right(); ++x)
            found += image.pixelColor(x, y) == colour ? 1 : 0;
    }
    return found;
}

} // namespace

TEST_CASE("File types by name")
{
    const Wording russian(Language::Russian), english(Language::English);
    struct Case { QString name; bool isFolder; QString letters, russian, english; };
    for (const Case& c : {
             Case{"Договор.docx", false, "DOCX", "документ Word", "Word document"},
             Case{"REPORT.PDF", false, "PDF", "документ PDF", "PDF document"},
             Case{"a.xyz", false, "XYZ", "файл XYZ", "XYZ file"},
             Case{"a.extension", false, "", "файл", "file"},
             Case{".bashrc", false, "", "файл", "file"},
             Case{"без имени", false, "", "файл", "file"},
             Case{"архив.tar.gz", false, "GZ", "архив", "archive"},
             Case{"v1.docx", true, "", "папка", "folder"},
             Case{"фото.JPG", false, "JPG", "картинка JPEG", "JPEG picture"},
             Case{"фото.webp", false, "WEBP", "картинка WEBP", "WEBP picture"},
             Case{"x.AppImage", false, "APPIMAGE", "программа", "program"},
             Case{".config.json", false, "JSON", "данные", "data"},
             Case{"a.", false, "", "файл", "file"},
             Case{"a.файл", false, "", "файл", "file"},
             Case{"a.b c", false, "", "файл", "file"},
             Case{"v1.2", false, "2", "файл 2", "2 file"},
             Case{"", false, "", "файл", "file"},
         }) {
        INFO(c.name.toStdString());
        const FileType type = typeOf(c.name, c.isFolder);
        CHECK(type.letters == c.letters);
        CHECK(wordsOf(type, russian) == c.russian);
        CHECK(wordsOf(type, english) == c.english);
        CHECK(type.isFolder == c.isFolder);

        const QImage image = drawn(type);
        const QRect band(4, 72, 88, 26);
        if (c.letters.isEmpty()) {
            for (const QColor& colour : bandColours())
                CHECK(count(image, colour, image.rect()) == 0);
        } else {
            CHECK(bandColours().contains(type.band));
            CHECK(count(image, type.band, band) > 500);
            CHECK(count(image, Qt::white, band) > 10);
            // The letters end before the edges.
            CHECK(count(image, Qt::white, {0, 72, 3, 26}) == 0);
            CHECK(count(image, Qt::white, {92, 72, 4, 26}) == 0);
        }
    }
    CHECK(count(drawn(typeOf("a", true), {96, 80}), QColor("#dcefe9"), {0, 0, 96, 80}) > 3'000);
}

TEST_CASE("Names and folders of files")
{
    struct Case { QByteArray uri; QString name, folder; };
    const QString unknown(QChar::ReplacementCharacter);
    for (const Case& c : {
             Case{"file:///home/u/a%20b.txt", "a b.txt", "/home/u"},
             Case{"file:///a", "a", "/"},
             Case{"file:///home/u/folder/", "folder", "/home/u"},
             Case{"smb://server/share/x.docx", "x.docx", "smb://server/share"},
             Case{"file:///u/a%2Fb", "a/b", "/u"},
             Case{"file:///u/%FF.txt", unknown + ".txt", "/u"},
             Case{"file:///u/a%0Ab%E2%80%A8c", "a" + unknown + "b" + unknown + "c", "/u"},
             // "exe.docx" that is really "xcod.exe": the mark turns the direction of writing.
             Case{"file:///u/%E2%80%AExcod.exe", unknown + "xcod.exe", "/u"},
             Case{"file:///u/%D7%A9%D7%9C%D7%95%D7%9D.pdf", "שלום.pdf", "/u"},
         }) {
        INFO(c.uri.toStdString());
        const FilePlace place = placeOf(c.uri);
        CHECK(place.name == c.name);
        CHECK(place.folder == c.folder);
    }
    CHECK(placeOf("file:///u/" + QByteArray(300, 'x')).name.size() == 256); // one that no file system allows
}
