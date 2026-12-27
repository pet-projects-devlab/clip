#include "history_fixture.hpp"

#include <catch2/generators/catch_generators.hpp>

using namespace clip;
using namespace clip::test;

namespace {

// Titles of the found entries, newest first.
QStringList found(HistoryStore& store, const QString& words)
{
    Query query;
    query.words = words;
    QStringList titles;
    for (const EntrySummary& entry : listed(store, query))
        titles << entry.title;
    return titles;
}

std::unique_ptr<HistoryStore> historyOf(const HistoryFile& file, const QStringList& texts)
{
    auto store = file.open();
    for (const QString& text : texts)
        REQUIRE(store->add(textCopy(text)));
    return store;
}

} // namespace

TEST_CASE("All words in any order")
{
    const HistoryFile file;
    const auto store = historyOf(file, {"Порядок оплаты", "Порядок", "Срок оплаты"});
    CHECK(found(*store, "оплаты поряд") == QStringList{"Порядок оплаты"});
}

TEST_CASE("Files are found by name and folder")
{
    const HistoryFile file;
    const auto store = historyOf(file, {"другое"});
    NewEntry copy;
    copy.files = {{QUrl::fromLocalFile("/home/u/Документы/Договор № 45.docx").toEncoded(), false, 1, 1}};
    REQUIRE(store->add(copy));

    CHECK(found(*store, "договор 45") == QStringList{"Договор № 45.docx"});
    CHECK(found(*store, "документы") == QStringList{"Договор № 45.docx"});
}

TEST_CASE("Special characters are ordinary")
{
    const HistoryFile file;
    const auto store = historyOf(file, {"скидка 100%", "1000 штук", "a_b", "acb", "он сказал \"да\"", "да", "C++ OR* x",
                                        "C++ или", "it's", "its"});
    CHECK(found(*store, "100%") == QStringList{"скидка 100%"});
    CHECK(found(*store, "a_b") == QStringList{"a_b"});
    CHECK(found(*store, "\"да\"") == QStringList{"он сказал \"да\""});
    CHECK(found(*store, "C++ OR*") == QStringList{"C++ OR* x"});
    CHECK(found(*store, "'") == QStringList{"it's"});
}

TEST_CASE("Empty query lists everything")
{
    const HistoryFile file;
    const auto store = historyOf(file, {"first", "second"});
    CHECK(found(*store, "") == QStringList{"second", "first"});
    CHECK(found(*store, " \t\n") == QStringList{"second", "first"});
}

TEST_CASE("One and two letter words")
{
    const HistoryFile file;
    const auto store = historyOf(file, {"ИП Иванов", "Тип договора", "Счёт № 7", "Иванов"});
    CHECK(found(*store, "№") == QStringList{"Счёт № 7"});
    CHECK(found(*store, "ип") == QStringList{"Тип договора", "ИП Иванов"});
    CHECK(found(*store, "ип иванов") == QStringList{"ИП Иванов"});
}

TEST_CASE("Case does not matter")
{
    const HistoryFile file;
    const auto store = historyOf(file, {"Договор ПОСТАВКИ Invoice", "иное"});
    CHECK(found(*store, "ДОГОВОР поставки iNVOICE").size() == 1);
    CHECK(found(*store, "до").size() == 1);
}

TEST_CASE("Yo and ye are the same")
{
    const HistoryFile file;
    const auto store = historyOf(file, {"Ёлка", "елка", "палка"});
    CHECK(found(*store, "елка") == QStringList{"елка", "Ёлка"});
    CHECK(found(*store, "ёлка") == QStringList{"елка", "Ёлка"});
}

TEST_CASE("Separate marks do not matter")
{
    const HistoryFile file;
    const auto store = historyOf(file, {QStringLiteral("договорнои\u0306"), "другое"});
    CHECK(found(*store, "договорной").size() == 1);
    CHECK(found(*store, "й").size() == 1);
}

TEST_CASE("Very long text")
{
    const HistoryFile file;
    const auto store = file.open();
    QString text = "начальное " + QStringLiteral("я").repeated(1'000'100 - 10 - 9) + " конечное";
    REQUIRE(text.size() == 1'000'100);
    const qint64 id = valueOf(store->add(textCopy(text)));

    CHECK(found(*store, "начальное").size() == 1);
    CHECK(found(*store, "конечное").isEmpty());
    const Entry entry = valueOf(store->entry(id));
    CHECK(entry.summary.searchableInPart);
    CHECK((entry.formats.value(0).data == text.toUtf8())); // too long to print
}

TEST_CASE("Unusual characters in a text")
{
    const HistoryFile file;
    const auto store = file.open();
    SECTION("invalid UTF-8, zeros and letters outside the basic plane")
    {
        NewEntry copy;
        copy.formats = {{"text/plain", QByteArray("bad\xff ze\0ro ", 11) + QStringLiteral("𝄞𝄞𝄞").toUtf8()}};
        REQUIRE(store->add(copy));
        const QStringList all{QStringLiteral("bad\uFFFD ze ro 𝄞𝄞𝄞")};
        CHECK(found(*store, "") == all);
        CHECK(found(*store, "bad ro") == all);
        CHECK(found(*store, "𝄞𝄞") == all);
        CHECK(found(*store, "𝄞𝄞𝄞") == all);
        CHECK(found(*store, "𝄞𝄞𝄞𝄞").isEmpty());
    }
    SECTION("the limit counts characters, not halves of them")
    {
        const QString note = QStringLiteral("𝄞");
        CHECK_FALSE(valueOf(store->entry(valueOf(store->add(textCopy(note.repeated(1'000'000)))))).summary.searchableInPart);
        CHECK(valueOf(store->entry(valueOf(store->add(textCopy(note.repeated(1'000'001)))))).summary.searchableInPart);
        CHECK(found(*store, note.repeated(3)).size() == 2);
    }
}

TEST_CASE("Very long queries")
{
    const HistoryFile file;
    QStringList words, shortWords;
    for (int i = 0; i < 1'000; ++i)
        words << QStringLiteral("слово%1").arg(i);
    for (int i = 0; i < 100; ++i)
        shortWords << QString::number(i);
    const QString text = words.join(' ');
    const QString longWord = QStringLiteral("абвгд").repeated(2'000);
    const auto store = historyOf(file, {text, longWord});

    CHECK(found(*store, text).size() == 1);
    CHECK(found(*store, shortWords.join(' ').repeated(20)).size() == 1);
    QStringList pairs;
    for (char16_t first = u'а'; first <= u'я'; ++first) {
        for (char16_t second = u'!'; second <= u'~'; ++second)
            pairs << QString(QChar(first)) + QChar(second);
    }
    REQUIRE(store->add(textCopy(pairs.join(' '))));
    CHECK(found(*store, pairs.join(' ')).size() == 1);
    CHECK(found(*store, longWord).size() == 1);
    CHECK(found(*store, longWord + "е").isEmpty());
}

TEST_CASE("Filters apply together")
{
    const HistoryFile file;
    const auto store = file.open();
    const Program kate{"kate", "Kate"}, firefox{"firefox", "Firefox"};
    struct Case {
        QString text;
        Program program;
        qint64 time;
        bool pinned;
    };
    const QList<Case> cases{{"https://a.example/договор", kate, 150, true}, // meets all
                            {"https://a.example/другое", kate, 150, true},
                            {"C:\\договор", kate, 150, true}, // a text, not a link
                            {"https://b.example/договор", kate, 150, false},
                            {"https://c.example/договор", firefox, 150, true},
                            {"https://d.example/договор", kate, 99, true}};
    for (const Case& one : cases) {
        NewEntry copy = textCopy(one.text, one.time);
        copy.program = one.program;
        REQUIRE(store->setPinned(valueOf(store->add(copy)), one.pinned));
    }
    Query query;
    query.words = "договор";
    query.types = {EntryType::Link, EntryType::Files};
    query.pinnedOnly = true;
    query.programId = "kate";
    query.fromMs = 100;
    query.toMs = 200;

    const QList<EntrySummary> entries = listed(*store, query);

    REQUIRE(entries.size() == 1);
    CHECK(entries[0].title == cases[0].text);
    CHECK(valueOf(store->count(query)) == 1);

    query.programId = "unknown";
    CHECK(listed(*store, query).isEmpty());
}

TEST_CASE("Time range borders")
{
    const HistoryFile file;
    const auto store = file.open();
    REQUIRE(store->add(textCopy("at the start", 1'000)));
    REQUIRE(store->add(textCopy("at the end", 2'000)));
    Query query;
    query.fromMs = 1'000;
    query.toMs = 2'000;

    const QList<EntrySummary> entries = listed(*store, query);

    REQUIRE(entries.size() == 1);
    CHECK(entries[0].title == QStringLiteral("at the start"));
}

TEST_CASE("Pages with new entries in between")
{
    const HistoryFile file;
    const auto store = file.open();
    QStringList expected;
    for (int i = 0; i < 25; ++i) {
        const QString text = QStringLiteral("запись %1").arg(i);
        REQUIRE(store->add(textCopy(text)));
        REQUIRE(store->add(textCopy(QStringLiteral("other %1").arg(i))));
        expected.prepend(text);
    }
    Query query;
    query.words = GENERATE("запись", "за"); // through the index and through the scan

    QStringList read;
    std::optional<qint64> before;
    for (const int size : {10, 10, 5, 0}) {
        const QList<EntrySummary> entries = valueOf(store->page(query, 10, before));
        REQUIRE(entries.size() == size);
        for (const EntrySummary& entry : entries) {
            read << entry.title;
            before = entry.position;
        }
        REQUIRE(store->add(textCopy(QStringLiteral("новая запись %1").arg(size))));
    }

    CHECK(read == expected);
}

TEST_CASE("Count of matches")
{
    const HistoryFile file;
    const auto store = historyOf(file, {"договор 1", "договор 2", "до", "https://example.com/договор", "иное"});
    Query query;
    CHECK(valueOf(store->count(query)) == 5);
    query.words = "договор";
    query.types = {EntryType::Text};
    CHECK(valueOf(store->count(query)) == 2);
    CHECK(listed(*store, query).size() == 2);
    query.words = "до";
    CHECK(valueOf(store->count(query)) == 3);
    CHECK(listed(*store, query).size() == 3);
}

TEST_CASE("List of programs")
{
    const HistoryFile file;
    const auto store = file.open();
    CHECK(valueOf(store->programs()).isEmpty());
    const Program kate{"kate", "Kate"}, firefox{"firefox", "Firefox"};
    const auto add = [&](const QString& text, const std::optional<Program>& program) {
        NewEntry copy = textCopy(text);
        copy.program = program;
        REQUIRE(store->add(copy));
    };
    add("1", kate);
    add("2", firefox);
    add("3", std::nullopt);
    CHECK(valueOf(store->programs()) == QList<Program>{firefox, kate});
    add("4", kate);
    CHECK(valueOf(store->programs()) == QList<Program>{kate, firefox});

    add("5", Program{"gimp", "GIMP"});
    CHECK(valueOf(store->programs()).size() == 3);
    REQUIRE(store->remove({listed(*store).first().id}));
    CHECK(valueOf(store->programs()) == QList<Program>{kate, firefox});
}
