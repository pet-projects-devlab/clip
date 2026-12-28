#include "helpers.hpp"
#include "played_paste.hpp"
#include "window_fixture.hpp"

#include <QClipboard>
#include <QMimeData>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

const QList<Format> rich{{"text/plain;charset=utf-8", "Договор"},
                         {"text/html", "<b>Договор</b>\xff\xfe end"},
                         {"text/rtf", "{\\rtf1 x}"},
                         {"application/x-openoffice-embed-source-xml;windows_formatname=\"Star Embed Source (XML)\"", QByteArray("PK\x03\x04\0\x01", 6)}};

NewEntry copyOf(const QList<Format>& formats)
{
    NewEntry copy;
    copy.formats = formats;
    return copy;
}

// Names that the clipboard of X11 adds, or uses for plain text.
QStringList withoutUsual(QStringList names)
{
    for (const char* usual : {"text/plain", "text/plain;charset=utf-8", "UTF8_STRING", "STRING", "TEXT", "COMPOUND_TEXT", "TARGETS",
                              "MULTIPLE", "TIMESTAMP", "SAVE_TARGETS"})
        names.removeAll(QString::fromLatin1(usual));
    return names;
}

bool says(const WindowTest& test, const char* notice, const QString& words)
{
    return eventually([&] { return test.child(notice)->isVisible() && test.label(notice) == words; });
}

} // namespace

TEST_CASE("Copy with all formats")
{
    PlayedPaste played;
    WindowTest test;
    prepare(test.file, [&](HistoryStore& store) { REQUIRE(store.add(copyOf(rich))); });
    test.timings.copiedNoticeMs = 300;
    test.open();
    test.window->attach(played.desktop, played.paste);
    if (GENERATE(true, false)) {
        test.press(Qt::Key_Return); // without a program to paste into
    } else {
        played.desktop.before = PlayedPasteDesktop::target();
        test.press(Qt::Key_C, Qt::ControlModifier);
    }
    REQUIRE(says(test, "copied", "Скопировано"));
    const auto found = pasted();
    for (const Format& format : rich)
        CHECK(found.value(QString::fromLatin1(format.name)) == format.data);
    CHECK(found.value("text/plain") == rich[0].data);
    CHECK(found.value("application/x-clip-entry") == "1"); // so that Clip does not record it
    CHECK(withoutUsual(found.keys()).size() == 4);
    CHECK(eventually([&] { return !test.child("copied")->isVisible(); }));
    CHECK(test.window->isVisible());

    // The button does the same.
    const OtherCopy other("other");
    REQUIRE(eventually([] { return QApplication::clipboard()->text() == u"other"; }));
    test.click("copy");
    REQUIRE(says(test, "copied", "Скопировано"));
    CHECK(QApplication::clipboard()->mimeData()->data("text/rtf") == rich[2].data);
    CHECK(played.desktop.sent.isEmpty());
}

TEST_CASE("Copy without formatting")
{
    WindowTest test;
    prepare(test.file, [&](HistoryStore& store) {
        REQUIRE(store.add(textCopy("only text")));
        REQUIRE(store.add(copyOf(rich)));
    });
    test.open();
    const bool byButton = GENERATE(false, true);
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    if (byButton)
        test.click("copyPlain");
    else
        test.press(Qt::Key_Return, Qt::ShiftModifier);
    REQUIRE(says(test, "copied", "Скопировано"));
    const auto found = pasted();
    CHECK(found.value("text/plain") == rich[0].data);
    CHECK(withoutUsual(found.keys()) == QStringList{"application/x-clip-entry"});

    // There is nothing to leave out here.
    test.press(Qt::Key_Down);
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    CHECK_FALSE(test.child("copyPlain")->isVisible());
    CHECK(test.child("copy")->isVisible());
}

TEST_CASE("No plain text to copy")
{
    WindowTest test;
    prepare(test.file, [&](HistoryStore& store) { REQUIRE(store.add(copyOf({{"text/rtf", "{\\rtf1 x}"}}))); });
    const OtherCopy other("other");
    test.open();
    test.press(Qt::Key_Return, Qt::ShiftModifier);
    CHECK(says(test, "changeFailed", "В этой записи нет простого текста"));
    CHECK(QApplication::clipboard()->text() == u"other");
    CHECK_FALSE(QApplication::clipboard()->ownsClipboard());
    CHECK_FALSE(test.child("copyPlain")->isVisible());
}

TEST_CASE("Copied files are never cut")
{
    WindowTest test;
    prepare(test.file, [&](HistoryStore& store) {
        NewEntry copy = copyOf({{"text/uri-list", "file:///a%20b.txt\r\nfile:///c"}, {"x-special/gnome-copied-files", "cut\nfile:///a%20b.txt\nfile:///c"},
                                {"application/x-kde-cutselection", "1"}, {"text/plain", "/a b.txt\n/c"}});
        copy.files = {FileDetails{"file:///a%20b.txt", {}, {}, {}}, FileDetails{"file:///c", {}, {}, {}}};
        REQUIRE(store.add(copy));
    });
    test.open();
    // Without formatting makes no difference for files.
    test.press(Qt::Key_Return, GENERATE(Qt::NoModifier, Qt::ShiftModifier));
    REQUIRE(says(test, "copied", "Скопировано"));
    const auto found = pasted();
    CHECK(found.value("text/uri-list").trimmed() == "file:///a%20b.txt\r\nfile:///c");
    CHECK(found.value("x-special/gnome-copied-files") == "copy\nfile:///a%20b.txt\nfile:///c");
    CHECK_FALSE(found.contains("application/x-kde-cutselection"));
    CHECK(found.contains("application/x-clip-entry"));
}

TEST_CASE("Failed copy leaves the clipboard alone")
{
    WindowTest test;
    qint64 id = 0;
    prepare(test.file, [&](HistoryStore& store) {
        REQUIRE(store.add(textCopy("a")));
        id = valueOf(store.add(textCopy("b")));
    });
    const OtherCopy other("other");
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    std::atomic<bool> gone = false;
    test.service->occupy([&](HistoryStore* store) { gone = store->remove({id}).ok(); });
    REQUIRE(eventually([&] { return gone.load(); }));
    test.press(Qt::Key_Return);
    CHECK(says(test, "changeFailed", "Не удалось скопировать: записи больше нет"));
    CHECK(QApplication::clipboard()->text() == u"other");
    CHECK(eventually([&] { return test.titles() == QStringList{"a"}; }));
}
