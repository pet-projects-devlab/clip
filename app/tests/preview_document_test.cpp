#include "clipboard.hpp"
#include "file_watch.hpp"
#include "preview_document.hpp"
#include "printing.hpp"

#include <QApplication>
#include <QBuffer>
#include <QElapsedTimer>
#include <QMimeData>
#include <QTcpServer>
#include <QTest>
#include <QTextBlock>
#include <QTextTable>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

Entry entryOf(const QByteArray& html, const QByteArray& plain = "the plain text")
{
    Entry entry;
    entry.summary.formatted = true;
    if (!plain.isNull())
        entry.formats << Format{"text/plain", plain};
    entry.formats << Format{"text/html", html};
    return entry;
}

Look lightLook() { return Look(false, QApplication::font()); }

int pixelsOf(const QImage& image, const QColor& colour)
{
    int found = 0;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            found += image.pixelColor(x, y) == colour ? 1 : 0;
    return found;
}

} // namespace

TEST_CASE("Nothing is loaded from network or disk")
{
    QTcpServer server;
    REQUIRE(server.listen(QHostAddress::LocalHost));
    int connections = 0;
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] { ++connections; });

    const QTemporaryDir folder;
    QImage picture(30, 30, QImage::Format_RGB32);
    picture.fill(Qt::red);
    REQUIRE(picture.save(folder.filePath("picture.png")));
    QFile sheet(folder.filePath("style.css"));
    REQUIRE(sheet.open(QIODevice::WriteOnly));
    sheet.write("p { color: red; }");
    sheet.close();
    QByteArray embedded;
    QBuffer buffer(&embedded);
    REQUIRE(picture.save(&buffer, "PNG"));

    const QString web = QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort());
    const QString disk = QUrl::fromLocalFile(folder.path()).toString() + '/';
    const QString html = QStringLiteral(
        "<html><head><link rel='stylesheet' type='text/css' href='%1style.css'><link rel='stylesheet' type='text/css' href='%2style.css'>"
        "<style>@import url('%2style.css'); td { background-image: url('%2picture.png'); }</style></head>"
        "<body background='%2picture.png' style=\"background-image: url('%1picture.png')\">"
        "<p style=\"background-image: url('%2picture.png')\">a<img src='%1picture.png'>b<img src='%2picture.png'>"
        "c<img src='%3/picture.png' width=200 height=200>d<img src='data:image/png;base64,%4'></p>"
        "<table background='%2picture.png'><tr><td background='%2picture.png'>x</td></tr></table></body></html>")
        .arg(web, disk, folder.path(), QString::fromLatin1(embedded.toBase64()));

    const auto show = [](QTextDocument* document) {
        PreviewView view;
        view.resize(500, 400);
        view.setPalette(paletteOf(coloursOf(false)));
        view.setDocument(document);
        view.show();
        REQUIRE(QTest::qWaitForWindowExposed(&view));
        const QImage image = view.grab().toImage();
        QTest::qWait(50);
        view.setDocument(nullptr);
        return image;
    };
    {
        // The control: Qt's own document does look at the files, so the watch works and is needed.
        const FileWatch watch(folder.path());
        QTextDocument ordinary;
        ordinary.setHtml(html);
        CHECK(pixelsOf(show(&ordinary), Qt::red) > 0);
        CHECK(watch.touched().filter("picture.png").size() > 0);
        CHECK(watch.touched().filter("style.css").size() > 0);
    }
    const FileWatch watch(folder.path());
    const Preview preview = previewOf(entryOf(html.toUtf8()), lightLook());
    CHECK(preview.isFormatted);
    const QImage image = show(preview.document.get());
    CHECK(watch.touched() == QStringList());
    CHECK(connections == 0);
    CHECK(pixelsOf(image, Qt::red) == 0);
    CHECK(preview.document->toRawText().count(QChar::ObjectReplacementCharacter) == 4);

    // A placeholder is drawn, in the size of an icon whatever the text asks for.
    const Preview only = previewOf(entryOf("<img src='x.png' width=300 height=300>"), lightLook());
    CHECK(pixelsOf(show(only.document.get()), coloursOf(false).ink) > 10);
    CHECK(only.document->size().height() < 100);
}

TEST_CASE("Links cannot be opened")
{
    const Preview preview = previewOf(entryOf("<p>see <a href='http://example.com/x'>the link itself</a> here</p>"), lightLook());
    PreviewView view;
    view.setDocument(preview.document.get());
    view.resize(400, 200);
    view.show();
    REQUIRE(QTest::qWaitForWindowActive(&view));
    const QString before = view.toPlainText();
    CHECK(before == u"see the link itself here");
    QTextCursor inside(preview.document.get());
    inside.setPosition(9);
    CHECK(inside.charFormat().fontUnderline()); // still recognisable
    CHECK(view.anchorAt(view.cursorRect(inside).center()).isEmpty());
    QTest::mouseClick(view.viewport(), Qt::LeftButton, {}, view.cursorRect(inside).center());
    view.setFocus();
    for (const Qt::Key key : {Qt::Key_Tab, Qt::Key_Return, Qt::Key_Enter, Qt::Key_Space})
        QTest::keyClick(&view, key);
    CHECK(view.toPlainText() == before);
    CHECK_FALSE(view.textInteractionFlags().testAnyFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard | Qt::TextEditable));
    view.setDocument(nullptr);
}

TEST_CASE("Oversized formatting falls back to plain text")
{
    const auto nested = [](int depth) {
        return QByteArray("<table><tr><td>").repeated(depth) + "x" + QByteArray("</td></tr></table>").repeated(depth);
    };
    const auto padded = [](int size) { return QByteArray("<b>bold</b><!--") + QByteArray(size - 18, 'x') + "-->"; };
    struct Case { const char* name; QByteArray html; bool isShown; };
    for (const Case& c : {Case{"300 KB", padded(300'000), true}, Case{"301 KB", padded(301'000), false},
                          Case{"500 tables", QByteArray("<table><tr><td>x</td></tr></table>").repeated(500), true},
                          Case{"501 tables", QByteArray("<TABLE><tr><td>x</td></tr></TABLE>").repeated(501), false},
                          Case{"8 deep", nested(8), true}, Case{"9 deep", nested(9), false},
                          Case{"5000 deep", nested(5'000), false},
                          Case{"not tables", QByteArray("<tablet>x</tablet>").repeated(600), true},
                          // Small enough by the limits above, but Qt would need seconds or minutes for them.
                          Case{"20001 tags", QByteArray("<p>x").repeated(20'001), false},
                          Case{"100 elements deep", QByteArray("<div>").repeated(100) + "x", true},
                          Case{"101 elements deep", QByteArray("<div>").repeated(101) + "x", false},
                          Case{"end tags that end nothing", QByteArray("<div></b>").repeated(101), false},
                          Case{"2001 list items", "<ul>" + QByteArray("<li>x").repeated(2'001), false},
                          Case{"1001 pictures", QByteArray("<img src=x>").repeated(1'001), false},
                          Case{"1000 cells", "<table><tr>" + QByteArray("<td>x").repeated(1'000), true},
                          Case{"1001 cells", "<table><tr>" + QByteArray("<td>x").repeated(1'001), false},
                          Case{"one cell of a million", "<table><tr><td colspan='1000' rowspan=1000>x</table>", false},
                          Case{"130 cells four deep", nested(3).replace("x", "<table><tr>" + QByteArray("<td>y").repeated(130) + "</table>"), false},
                          // Tags that are easily read otherwise than Qt does.
                          Case{"comment in an attribute", "<a title=\"<!--\">" + QByteArray("<div>").repeated(101) + "x", false},
                          Case{"end of a tag in an attribute", QByteArray("<div title='/>'>").repeated(101) + "x", false},
                          Case{"space before the name", QByteArray("< div>").repeated(101) + "x", false},
                          Case{"unusual names", QByteArray("<_x>").repeated(101) + "x", false},
                          Case{"quoted names", QByteArray("<\"div\">").repeated(101) + "x", false},
                          Case{"blocks by style", QByteArray("<p><span style='display:block'>").repeated(60) + "x", false},
                          Case{"coded names", "<table><tr><t&#100; colspan=1000>x</table>", false},
                          Case{"span named twice", "<table><tr><td title='colspan=1' colspan=1000 rowspan=1000>x</table>", false},
                          Case{"cells without a table", QByteArray("<td>x</table>").repeated(501), false},
                          Case{"elements that hold nothing", QByteArray("<p>a<wbr>b<input>c</p>").repeated(500), true},
                          Case{"paragraphs that end what is in them", QByteArray("<p><b>x</p>").repeated(500), true},
                          Case{"style sheet with a space", "< style>" + QByteArray("b{color:red}").repeated(20'000) + "</style><b>x</b>", true},
                          Case{"tags in comments", "<!--" + QByteArray("<w:x>").repeated(500) + "-->x", true},
                          Case{"style sheet", "<style>" + QByteArray("b{color:red}").repeated(20'000) + "</style><b>x</b>", true}}) {
        INFO(c.name);
        QElapsedTimer clock;
        clock.start();
        const Preview preview = previewOf(entryOf(c.html), lightLook());
        CHECK(preview.isFormatted == c.isShown);
        CHECK(preview.isTooComplex == !c.isShown);
        CHECK((preview.document->toPlainText() == u"the plain text") == !c.isShown);
        CHECK(clock.elapsed() < 5'000); // far above what it takes; it must not grow with the depth
    }
    // Without plain text only the note is left.
    const Preview none = previewOf(entryOf(nested(9), {}), lightLook());
    CHECK(none.isTooComplex);
    CHECK_FALSE(none.document);
}

TEST_CASE("Formatting that ends with a zero byte")
{
    const QByteArray zero(1, '\0');
    // What LibreOffice Writer 26.8 offers, without most of its style sheet.
    const QByteArray writer = "<!DOCTYPE html>\n<html>\n<head>\n\t<meta http-equiv=\"content-type\" content=\"text/html; charset=utf-8\"/>\n\t<title></title>\n"
                              "\t<style type=\"text/css\">\n\t\th1 { margin-bottom: 0.08in }\n\t</style>\n</head>\n"
                              "<body lang=\"en-US\" link=\"#000080\" vlink=\"#800000\" dir=\"ltr\"><h1 class=\"western\">\nДоговор № 45</h1>\n"
                              "<p>Some <b>bold</b> words</p>\n</body>\n</html>" + zero;
    const QString wide = QChar(QChar::ByteOrderMark) + QStringLiteral("<p>wide</p>") + QChar(u'\0');
    struct Case { const char* name; QByteArray html; QString shown; };
    for (const Case& c : {Case{"Writer", writer, "Договор № 45\nSome bold words"}, Case{"several", "<p>words</p>" + zero + zero, "words"},
                          Case{"UTF-16", QByteArray(reinterpret_cast<const char*>(wide.utf16()), wide.size() * 2), "wide"},
                          Case{"inside the text", "<p>a" + zero + "b</p>", QStringLiteral("a\ufffdb")}}) {
        INFO(c.name);
        const Entry entry = entryOf(c.html);
        CHECK(previewOf(entry, lightLook()).document->toPlainText() == c.shown);
        CHECK(clipboardDataOf(entry)->data("text/html") == c.html);
        CHECK(previewOf(entryOf(c.html, {}), lightLook()).characters == c.shown.size()); // counted in what is shown
    }
}
