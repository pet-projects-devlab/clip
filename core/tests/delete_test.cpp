#include "history_fixture.hpp"

#include <QElapsedTimer>
#include <QRandomGenerator>

#include <catch2/generators/catch_generators.hpp>

using namespace clip;
using namespace clip::test;

namespace {

QByteArray noise(qsizetype size, quint32 seed)
{
    QByteArray bytes(size, Qt::Uninitialized);
    QRandomGenerator random(seed);
    random.generate(bytes.begin(), bytes.end());
    return bytes;
}

NewEntry pictureCopy(const QByteArray& data)
{
    NewEntry copy;
    copy.formats = {{"image/png", data}};
    return copy;
}

QList<qint64> idsOf(const QList<EntrySummary>& entries)
{
    QList<qint64> ids;
    for (const EntrySummary& entry : entries)
        ids << entry.id;
    return ids;
}

} // namespace

TEST_CASE("Deleted entries can be restored")
{
    const HistoryFile file;
    const auto store = file.open();
    QList<qint64> ids;
    for (const char* text : {"запись 1", "запись 2", "запись 3", "запись 4"})
        ids << valueOf(store->add(textCopy(text)));
    REQUIRE(store->setPinned(ids[1], true));
    const QList<EntrySummary> before = listed(*store);
    Query search;
    search.words = "запись";

    const qint64 deletion = valueOf(store->remove({ids[1], ids[2], 999}));

    CHECK(idsOf(listed(*store)) == QList<qint64>{ids[3], ids[0]});
    CHECK(idsOf(listed(*store, search)) == QList<qint64>{ids[3], ids[0]});
    CHECK(valueOf(store->count({})) == 2);
    CHECK(valueOf(store->count(search)) == 2);
    CHECK(errorOf(store->entry(ids[1])) == StoreError::NotFound);
    CHECK(errorOf(store->setPinned(ids[1], false)) == StoreError::NotFound);

    CHECK(valueOf(store->restore(deletion)) == 2);
    CHECK(listed(*store) == before);
}

TEST_CASE("Each deletion is undone on its own")
{
    const HistoryFile file;
    const auto store = file.open();
    const qint64 a = valueOf(store->add(textCopy("a"))), b = valueOf(store->add(textCopy("b")));
    const qint64 first = valueOf(store->remove({a}));
    const qint64 second = valueOf(store->remove({b}));

    REQUIRE(store->erase(second));
    CHECK(valueOf(store->restore(second)) == 0);
    CHECK(valueOf(store->restore(first)) == 1);

    // The number of an old deletion never comes back.
    CHECK(valueOf(store->remove({a})) > second);
    CHECK(valueOf(store->restore(first)) == 0);
}

TEST_CASE("Undo ends at the next start")
{
    const HistoryFile file;
    qint64 deletion = 0;
    {
        const auto store = file.open();
        REQUIRE(store->add(textCopy("останется")));
        deletion = valueOf(store->remove({valueOf(store->add(textCopy("исчезнет")))}));
    }
    const auto store = file.open();
    CHECK(valueOf(store->restore(deletion)) == 0);
    CHECK(listed(*store).size() == 1);
    CHECK_FALSE(file.allBytes().contains(QStringLiteral("исчезнет").toUtf8()));
}

TEST_CASE("Copying a deleted entry again")
{
    const HistoryFile file;
    const auto store = file.open();
    const qint64 id = valueOf(store->add(textCopy("text", 1'000)));
    REQUIRE(store->setPinned(id, true));
    const qint64 deletion = valueOf(store->remove({id}));
    REQUIRE(store->add(textCopy("text", 2'000)));

    CHECK(valueOf(store->restore(deletion)) == 0);

    const QList<EntrySummary> entries = listed(*store);
    REQUIRE(entries.size() == 1);
    CHECK_FALSE(entries[0].pinned);
    CHECK(entries[0].firstCopiedMs == 2'000);
}

TEST_CASE("Erased text is in no history file")
{
    const HistoryFile file;
    const auto store = file.open();
    const QString secret = QStringLiteral("Щъюбэжцх Секрет");
    const QByteArray html = "<b class=\"zq9xw7\">Щъюбэжцх</b>";
    REQUIRE(store->add(textCopy("обычный текст")));
    const qint64 id = valueOf(store->add(formattedCopy(secret, html)));
    REQUIRE(store->add(textCopy("ещё один текст")));
    REQUIRE(file.allBytes().contains(secret.toUtf8()));
    REQUIRE(file.allBytes().contains(secret.toLower().toUtf8()));
    REQUIRE(file.allBytes().contains("zq9xw7"));

    Database& db = StoreAccess::database(*store);
    db.exec("CREATE VIRTUAL TABLE temp.letter_group USING fts5vocab(main, entry_search, row)");
    const auto groups = [&] {
        return db.number("SELECT count(*) FROM temp.letter_group WHERE instr(?, term) > 0", secret.toLower());
    };
    REQUIRE(groups() == secret.size() - 2);

    REQUIRE(store->erase(valueOf(store->remove({id}))));

    const QByteArray bytes = file.allBytes();
    CHECK_FALSE(bytes.contains(secret.toUtf8()));
    CHECK_FALSE(bytes.contains(secret.toLower().toUtf8()));
    CHECK_FALSE(bytes.contains(QStringLiteral("Щъюбэжцх").toUtf8()));
    CHECK_FALSE(bytes.contains(QStringLiteral("щъюбэжцх").toUtf8()));
    CHECK_FALSE(bytes.contains("zq9xw7"));
    CHECK(groups() == 0);
    CHECK(listed(*store).size() == 2);
}

TEST_CASE("Replaced formatting is in no history file")
{
    const HistoryFile file;
    const auto store = file.open();
    REQUIRE(store->add(formattedCopy("words", "<b class=\"zq9xw7\">words</b>")));
    REQUIRE(file.allBytes().contains("zq9xw7"));
    REQUIRE(store->add(formattedCopy("words", "<i>words</i>")));
    CHECK_FALSE(file.allBytes().contains("zq9xw7"));
}

TEST_CASE("Erased text is gone after long use")
{
    // Rows move between pages while entries come and go, and must not leave copies behind.
    const HistoryFile file;
    const auto store = file.open();
    QRandomGenerator random(GENERATE(1u, 2u, 3u));
    QList<std::pair<qint64, QByteArray>> present;
    QByteArrayList erased;
    for (int round = 0; round < 40; ++round) {
        for (int i = 0; i < 50; ++i) {
            const QByteArray mark = "mark" + QByteArray::number(random.generate64(), 36);
            const QString text = QString::fromLatin1(mark) + QStringLiteral(" x").repeated(random.bounded(150));
            present.emplace_back(valueOf(store->add(formattedCopy(text, "<b>" + mark + "</b>"))), mark);
        }
        QList<qint64> ids;
        for (int i = 0; i < 45; ++i) {
            const auto [id, mark] = present.takeAt(random.bounded(present.size()));
            ids << id;
            erased << mark;
        }
        REQUIRE(store->erase(valueOf(store->remove(ids))));
    }

    const QByteArray bytes = file.allBytes();
    QByteArrayList left;
    for (const QByteArray& mark : erased) {
        if (bytes.contains(mark))
            left << mark;
    }
    CHECK(left == QByteArrayList());
    CHECK(listed(*store).size() == present.size());
}

TEST_CASE("Shared data stays with the other entry")
{
    const HistoryFile file;
    const auto store = file.open();
    const QByteArray image = noise(100'000, 1);
    const QByteArray part = image.mid(500, 40);
    NewEntry withText = textCopy("text");
    withText.formats << Format{"image/png", image};
    const qint64 first = valueOf(store->add(pictureCopy(image)));
    const qint64 second = valueOf(store->add(withText));

    REQUIRE(store->erase(valueOf(store->remove({first}))));
    CHECK((valueOf(store->entry(second)).formats == withText.formats));
    CHECK(file.allBytes().contains(part));

    REQUIRE(store->erase(valueOf(store->remove({second}))));
    CHECK_FALSE(file.allBytes().contains(part));
}

TEST_CASE("Blocked cleanup is completed later")
{
    const HistoryFile file;
    OtherProcess reader(file.path(), "BEGIN; SELECT count(*) FROM entry");
    const auto store = file.open();
    REQUIRE(store->add(formattedCopy("words", "<b class=\"zq9xw7\">words</b>")));
    reader.begin();

    QElapsedTimer clock;
    clock.start();
    CHECK(store->add(formattedCopy("words", "<i>words</i>")));
    CHECK(clock.elapsed() < 1'000); // a save does not wait for the reader
    CHECK(file.allBytes().contains("zq9xw7")); // the reader still needs it

    SECTION("by the next save")
    {
        reader.finish();
        CHECK(store->add(textCopy("another")));
        CHECK(listed(*store).size() == 2);
    }
    SECTION("by the next erase")
    {
        const qint64 deletion = valueOf(store->remove({valueOf(store->add(textCopy("another")))}));
        CHECK(errorOf(store->erase(deletion)) == StoreError::Busy);
        reader.finish();
        CHECK(store->erase(deletion));
        CHECK(listed(*store).size() == 1);
    }
    CHECK_FALSE(file.allBytes().contains("zq9xw7"));
}

TEST_CASE("Files shrink after erasing")
{
    const HistoryFile file;
    const auto store = file.open();
    REQUIRE(store->add(textCopy("text")));
    QList<qint64> ids;
    for (quint32 i = 0; i < 4; ++i)
        ids << valueOf(store->add(pictureCopy(noise(5'000'000, i))));
    const qsizetype before = file.allBytes().size();

    REQUIRE(store->erase(valueOf(store->remove(ids))));

    CHECK(before - file.allBytes().size() >= 15'000'000);
    CHECK(listed(*store).size() == 1);
}

TEST_CASE("Erasing much text is quick")
{
    const HistoryFile file;
    const auto store = file.open();
    QString text;
    QRandomGenerator random(1);
    while (text.size() < 1'000'000)
        text += QString::number(random.generate64(), 36) + u' ';
    REQUIRE(store->add(textCopy("останется одно")));
    const qint64 id = valueOf(store->add(textCopy(text)));
    REQUIRE(store->add(textCopy("останется другое")));
    QElapsedTimer clock;
    clock.start();

    REQUIRE(store->erase(valueOf(store->remove({id}))));

    CHECK(clock.elapsed() < 3'000);
    Query query;
    query.words = "останется";
    CHECK(listed(*store, query).size() == 2);
    REQUIRE(store->add(textCopy("останется третье")));
    CHECK(listed(*store, query).size() == 3);
    CHECK_NOTHROW(StoreAccess::database(*store).exec("INSERT INTO entry_search(entry_search, rank) VALUES ('integrity-check', 1)"));
}

TEST_CASE("Picture of 50 megabytes")
{
    const HistoryFile file;
    const auto store = file.open();
    const NewEntry copy = pictureCopy(noise(50'000'000, 1));

    const qint64 id = valueOf(store->add(copy));
    CHECK((valueOf(store->entry(id)).formats == copy.formats));
    REQUIRE(store->erase(valueOf(store->remove({id}))));
    CHECK(file.allBytes().size() < 1'000'000);
}
