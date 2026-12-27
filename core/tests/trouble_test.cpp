#include "history_fixture.hpp"

#include <QElapsedTimer>

#include <catch2/generators/catch_generators.hpp>

using namespace clip;
using namespace clip::test;

namespace {

const QByteArray garbage = QByteArray("not a database, ").repeated(4);

HistoryStore::Opened openedAnyway(const HistoryFile& file)
{
    return valueOf(HistoryStore::open(file.path()));
}

void checkWorks(HistoryStore& store)
{
    CHECK(listed(store).isEmpty());
    REQUIRE(store.add(textCopy("new")));
    CHECK(listed(store).size() == 1);
}

} // namespace

TEST_CASE("Damaged file is kept and replaced")
{
    const HistoryFile file;
    REQUIRE(file.open()->add(textCopy("text")));
    overwrite(file.path(), 0, garbage);
    setMode(file.path(), 0644);
    const QByteArray damaged = bytesOf(file.path());

    const HistoryStore::Opened opened = openedAnyway(file);

    REQUIRE(opened.damagedFile);
    CHECK(QFileInfo(*opened.damagedFile).path() == file.folder());
    CHECK((bytesOf(*opened.damagedFile) == damaged));
    CHECK(modeOf(*opened.damagedFile) == 0600);
    checkWorks(*opened.store);
}

TEST_CASE("Second damage keeps both files")
{
    const HistoryFile file;
    QStringList kept;
    for (const char* mark : {"first", "second", "third"}) {
        (void)file.open();
        overwrite(file.path(), 0, mark + garbage);
        kept << openedAnyway(file).damagedFile.value();
        CHECK(bytesOf(kept.constLast()).startsWith(mark));
    }
    CHECK(kept.removeDuplicates() == 0);
    CHECK(bytesOf(kept[0]).startsWith("first"));
    CHECK(bytesOf(kept[1]).startsWith("second"));
}

TEST_CASE("Damage found while working")
{
    const HistoryFile file;
    const qint64 id = valueOf(file.open()->add(textCopy("text")));
    auto store = file.open();
    // Everything but the first page, which opening has already read.
    overwrite(file.path(), 4'096, QByteArray(bytesOf(file.path()).size() - 4'096, '\xff'));

    CHECK(errorOf(store->entry(id)) == StoreError::Damaged);
    store.reset();
    const HistoryStore::Opened replaced = valueOf(HistoryStore::replaceDamaged(file.path()));

    REQUIRE(replaced.damagedFile);
    CHECK(bytesOf(*replaced.damagedFile).endsWith("\xff\xff"));
    checkWorks(*replaced.store);
}

TEST_CASE("Damaged history takes its log along")
{
    const HistoryFile file;
    inKilledProcess([&] {
        const auto store = file.open();
        (void)store->add(textCopy("only in the log"));
        ::raise(SIGKILL);
    });
    const QByteArray log = bytesOf(file.path() + "-wal");
    REQUIRE(log.contains("only in the log"));
    overwrite(file.path(), 0, garbage);

    const HistoryStore::Opened opened = openedAnyway(file);

    REQUIRE(opened.damagedFile);
    CHECK((bytesOf(*opened.damagedFile + "-wal") == log));
    CHECK(modeOf(*opened.damagedFile + "-wal") == 0600);
    checkWorks(*opened.store);
}

TEST_CASE("Damaged search index is rebuilt")
{
    const char* damage = GENERATE("UPDATE entry_search_data SET block = zeroblob(length(block)) WHERE id = 10",
                                  "UPDATE entry_search_data SET block = CAST(replace(hex(zeroblob(length(block))), '00', x'ff') AS BLOB)"
                                  " WHERE id = 10",
                                  "UPDATE entry_search_data SET block = zeroblob(length(block)) WHERE id > 10",
                                  "UPDATE entry_search_data SET block = CAST(replace(hex(zeroblob(length(block))), '00', x'ff') AS BLOB)"
                                  " WHERE id > 10",
                                  "DELETE FROM entry_search_data WHERE id >= 10");
    CAPTURE(damage);
    const HistoryFile file;
    qint64 doomed = 0;
    {
        const auto store = file.open();
        REQUIRE(store->add(textCopy("договор поставки")));
        doomed = valueOf(store->add(textCopy("договор аренды")));
        REQUIRE(store->add(textCopy("счёт")));
    }
    const auto damageIndex = [&] { Database(file.path(), SQLITE_OPEN_READWRITE).exec(damage); };
    std::unique_ptr<HistoryStore> store;
    qsizetype contracts = 2, others = 1;

    // A zeroed structure record is a valid empty index: only opening can notice it.
    if (!QByteArray(damage).contains("zeroblob(length(block)) WHERE id = 10")) {
        // Damaged after opening, because opening repairs the index itself.
        SECTION("by a search")
        {
            store = file.open();
            damageIndex();
        }
        SECTION("by a save")
        {
            store = file.open();
            damageIndex();
            CHECK(store->add(textCopy("новый договор")));
            contracts = 3;
        }
        SECTION("by an erase")
        {
            store = file.open();
            damageIndex();
            CHECK(store->erase(valueOf(store->remove({doomed}))));
            contracts = 1;
        }
    }
    SECTION("by opening")
    {
        REQUIRE(file.open()->remove({doomed}));
        damageIndex();
        HistoryStore::Opened opened = openedAnyway(file);
        CHECK_FALSE(opened.damagedFile);
        store = std::move(opened.store);
        contracts = 1;
    }

    if (!store)
        return; // Catch2 looks for the sections with an extra run
    Query query;
    query.words = "договор";
    CHECK(listed(*store, query).size() == contracts);
    CHECK(listed(*store).size() == contracts + others);
    CHECK(QDir(file.folder()).entryList({"*damaged*"}).isEmpty());
    // The rebuilt index is complete and in step with the entries.
    CHECK_NOTHROW(StoreAccess::database(*store).exec("INSERT INTO entry_search(entry_search, rank) VALUES ('integrity-check', 1)"));
}

TEST_CASE("Full disk")
{
    const HistoryFile file;
    const auto store = file.open();
    const NewEntry earlier = formattedCopy("earlier", "<b>earlier</b>");
    const qint64 id = valueOf(store->add(earlier));
    const NewEntry large = textCopy(QStringLiteral("large ").repeated(50'000));
    Database& db = StoreAccess::database(*store);
    db.number("PRAGMA max_page_count = 1"); // lowers the limit to the present size

    CHECK(errorOf(store->add(large)) == StoreError::DiskFull);
    CHECK(listed(*store).size() == 1);
    CHECK(valueOf(store->entry(id)).formats == earlier.formats);

    db.number("PRAGMA max_page_count = 1000000");
    CHECK(store->add(large));
    CHECK(listed(*store).size() == 2);
}

TEST_CASE("History is busy")
{
    const HistoryFile file;
    OtherProcess writer(file.path(), "BEGIN IMMEDIATE");
    const auto store = file.open();
    writer.begin();
    QElapsedTimer clock;
    clock.start();

    CHECK(errorOf(store->add(textCopy("text"))) == StoreError::Busy);
    CHECK(clock.elapsed() < 5'000);
    CHECK(listed(*store).isEmpty());

    writer.finish();
    CHECK(store->add(textCopy("text")));
}
