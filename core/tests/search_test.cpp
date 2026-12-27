#include "history_fixture.hpp"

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
    CHECK(found(*store, longWord).size() == 1);
    CHECK(found(*store, longWord + "е").isEmpty());
}
