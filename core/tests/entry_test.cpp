#include "history_fixture.hpp"

using namespace clip;
using namespace clip::test;

namespace {

const QByteArray html("<p>a\0b\xff\xfe</p>", 12);
const QByteArray png("\x89PNG\r\n\x1a\n\0\0picture", 17);

EntrySummary summaryOf(HistoryStore& store, qint64 id)
{
    return valueOf(store.entry(id)).summary;
}

} // namespace

TEST_CASE("Entry survives reopening")
{
    const HistoryFile file;
    NewEntry copy = textCopy("Порядок оплаты", 1'000);
    copy.formats << Format{"text/html", html};
    copy.program = Program{"org.kde.kate", "Kate"};
    qint64 id = 0;
    Entry before;
    {
        const auto store = file.open();
        id = valueOf(store->add(copy));
        REQUIRE(store->setPinned(id, true));
        before = valueOf(store->entry(id));
    }
    const auto store = file.open();
    const Entry after = valueOf(store->entry(id));

    CHECK(after.formats == copy.formats);
    CHECK(after.summary == before.summary);
    CHECK(after.summary.pinned);
    CHECK(after.summary.firstCopiedMs == 1'000);
    CHECK(after.summary.lastCopiedMs == 1'000);
    CHECK(after.summary.program == copy.program);
    CHECK(after.summary.type == EntryType::Text);
    CHECK(after.summary.size == copy.formats[0].data.size() + html.size());

    REQUIRE(store->setPinned(id, false));
    CHECK_FALSE(summaryOf(*store, id).pinned);
    CHECK(errorOf(store->entry(id + 1)) == StoreError::NotFound);
    CHECK(errorOf(store->setPinned(id + 1, true)) == StoreError::NotFound);
}

TEST_CASE("Formats come back byte for byte")
{
    const HistoryFile file;
    const auto store = file.open();
    NewEntry copy;
    copy.formats = {{"text/plain;charset=utf-8", "text"},
                    {"text/html", html},
                    {"text/rtf", "{\\rtf1 same}"},
                    {"Application/RTF", "{\\rtf1 same}"},
                    {"application/x-openoffice-embed-source-xml;windows_formatname=\"Star Embed Source (XML)\"", "PK\3\4"},
                    {"application/x-openoffice-objectdescriptor-xml", "descriptor"},
                    {"image/png", png}};

    const qint64 id = valueOf(store->add(copy));

    CHECK(valueOf(store->entry(id)).formats == copy.formats);
    CHECK(StoreAccess::database(*store).number("SELECT count(*) FROM payload") == 6); // equal data is stored once
}

TEST_CASE("Other formats are dropped")
{
    const HistoryFile file;
    const auto store = file.open();
    NewEntry copy;
    copy.formats = {{"application/x-private", "secret"},
                    {"text/plain", "text"},
                    {"x-special/gnome-copied-files", "cut\nfile:///a"},
                    {"application/x-kde-cutselection", "1"},
                    {"application/vnd.portal.filetransfer", "key"}};

    const qint64 id = valueOf(store->add(copy));

    CHECK(valueOf(store->entry(id)).formats == QList<Format>{{"text/plain", "text"}});
}

TEST_CASE("Copy without usable formats is refused")
{
    const HistoryFile file;
    const auto store = file.open();
    NewEntry copy;
    copy.formats = {{"application/x-private", "secret"}, {"text/plain", ""}};

    CHECK(errorOf(store->add(copy)) == StoreError::NothingToSave);
    CHECK(errorOf(store->add({})) == StoreError::NothingToSave);
    CHECK(listed(*store).isEmpty());
}

TEST_CASE("File list keeps addresses and details")
{
    const HistoryFile file;
    const auto store = file.open();
    NewEntry copy;
    copy.files = {{"file:///home/u/%D0%B0%20b.txt", false, 1'500, 1'700'000'000'123},
                  {"file:///home/u/folder", true, std::nullopt, 5},
                  {"file:///home/u/unknown", std::nullopt, std::nullopt, std::nullopt},
                  {"file:///home/u/bad%FF%FEname", false, 0, 0},
                  {"smb://server/share/%D0%BE%D1%82%D1%87%D1%91%D1%82.docx", false, 500, 7}};

    const Entry entry = valueOf(store->entry(valueOf(store->add(copy))));

    CHECK(entry.files == copy.files);
    CHECK(entry.formats.isEmpty());
    CHECK(entry.summary.fileCount == 5);
    CHECK(entry.summary.filesSize == 2'000);
    CHECK(entry.summary.size == 0);

    copy.files = {{"file:///home/u/unknown", std::nullopt, std::nullopt, std::nullopt}};
    CHECK(summaryOf(*store, valueOf(store->add(copy))).filesSize == std::nullopt);
}

TEST_CASE("Entry types")
{
    const HistoryFile file;
    const auto store = file.open();
    const auto typeOf = [&](const QList<Format>& formats, const QList<FileDetails>& files = {}) {
        NewEntry copy;
        copy.formats = formats;
        copy.files = files;
        return summaryOf(*store, valueOf(store->add(copy))).type;
    };
    CHECK(typeOf({{"text/plain", "/a"}}, {{"file:///a", {}, {}, {}}}) == EntryType::Files);
    CHECK(typeOf({{"text/plain", " https://example.com/a "}}) == EntryType::Link);
    CHECK(typeOf({{"text/plain", "see https://example.com/a now"}}) == EntryType::Text);
    CHECK(typeOf({{"text/plain", "text"}, {"image/png", png}}) == EntryType::Text);
    CHECK(typeOf({{"text/html", html}, {"image/png", png}}) == EntryType::Image);
    CHECK(typeOf({{"text/html", html}}) == EntryType::Text);

    // What is and is not one web address.
    CHECK(typeOf({{"text/plain", "ftp://example.com"}}) == EntryType::Link);
    CHECK(typeOf({{"text/plain", "HTTPS://пример.рф/путь?a=1#b"}}) == EntryType::Link);
    CHECK(typeOf({{"text/plain", "https://"}}) == EntryType::Text);
    CHECK(typeOf({{"text/plain", "mailto:a@example.com"}}) == EntryType::Text);
    CHECK(typeOf({{"text/plain", "https://a.example https://b.example"}}) == EntryType::Text);
}

TEST_CASE("Titles")
{
    const HistoryFile file;
    const auto store = file.open();
    const auto titleOf = [&](const NewEntry& copy) { return summaryOf(*store, valueOf(store->add(copy))).title; };

    const QString line = QStringLiteral("слово ").repeated(50);
    CHECK(titleOf(textCopy("\n  Первая \t строка\r\n\n" + line)) == ("Первая строка " + line).left(200));
    CHECK(titleOf(textCopy(QStringLiteral("𝄞").repeated(201))) == QStringLiteral("𝄞").repeated(200));

    NewEntry files;
    files.files = {{"file:///home/u/%D0%B0%20b.txt", {}, {}, {}},
                   {"file:///home/u/folder/", true, {}, {}},
                   {"smb://server/share/%D0%BE%D1%82%D1%87%D1%91%D1%82.docx", {}, {}, {}}};
    CHECK(titleOf(files) == QStringLiteral("а b.txt, folder, отчёт.docx"));

    NewEntry picture;
    picture.formats = {{"image/png", png}};
    CHECK(titleOf(picture) == QString());
}

TEST_CASE("Description of a picture")
{
    const HistoryFile file;
    const auto store = file.open();
    NewEntry copy;
    copy.formats = {{"text/html", "<img>"}, {"image/png", png}, {"image/bmp", "BM"}};
    copy.imageSize = QSize(1920, 1080);
    copy.program = Program{"firefox", "Firefox"};
    REQUIRE(store->add(copy));

    const EntrySummary shown = listed(*store).value(0);

    CHECK(shown.type == EntryType::Image);
    CHECK(shown.imageSize == QSize(1920, 1080));
    CHECK(shown.imageFormat == "image/png");
    CHECK(shown.size == png.size() + 7);
    CHECK(shown.program == copy.program);
    CHECK_FALSE(shown.formatted);
}

TEST_CASE("Clock set back")
{
    const HistoryFile file;
    const auto store = file.open();
    const qint64 threeHours = 3 * 60 * 60 * 1000;
    REQUIRE(store->add(textCopy("before", 2 * threeHours)));
    REQUIRE(store->add(textCopy("after", threeHours)));

    const QList<EntrySummary> entries = listed(*store);

    REQUIRE(entries.size() == 2);
    CHECK(entries[0].title == QStringLiteral("after"));
    CHECK(entries[0].lastCopiedMs == threeHours);
    CHECK(entries[1].title == QStringLiteral("before"));
}

TEST_CASE("Thousands of files in one copy")
{
    const HistoryFile file;
    const auto store = file.open();
    NewEntry copy;
    for (int i = 0; i < 5'000; ++i)
        copy.files << FileDetails{"file:///home/u/many/file-" + QByteArray::number(i), false, 1'000'000'000, i};

    const Entry entry = valueOf(store->entry(valueOf(store->add(copy))));

    CHECK(entry.files == copy.files);
    CHECK(entry.summary.fileCount == 5'000);
    CHECK(entry.summary.filesSize == 5'000'000'000'000);
    CHECK(entry.summary.title.size() == 200);
    CHECK(entry.summary.title.startsWith(QStringLiteral("file-0, file-1, ")));
}
