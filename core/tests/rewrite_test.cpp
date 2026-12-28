#include "history_fixture.hpp"

#include <QRandomGenerator>

#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <functional>
#include <stop_token>
#include <thread>

#include <fcntl.h>
#include <sys/resource.h>
#include <sys/syscall.h>

using namespace clip;
using namespace clip::test;

namespace {

int syncError = 0; // what `sync_file_range` fails with

} // namespace

// Takes the place of the C library's function, because a disk that fails cannot be had here.
extern "C" int sync_file_range(int file, off64_t offset, off64_t count, unsigned int flags)
{
    if (syncError != 0) {
        errno = syncError;
        return -1;
    }
    return static_cast<int>(::syscall(SYS_sync_file_range, file, offset, count, flags));
}

namespace {

QString randomText(QRandomGenerator& random, qsizetype characters)
{
    QString text;
    while (text.size() < characters)
        text += QString::number(random.generate64(), 36) + u' ';
    return text.left(characters);
}

const QStringList ordinaryNames{"history.db", "history.db-shm", "history.db-wal"};

// 200 texts and an erased one, so that a rewrite is due; one of them is pinned.
std::unique_ptr<HistoryStore> filled(const HistoryFile& file)
{
    auto store = file.open();
    QRandomGenerator random(1);
    qint64 last = 0;
    for (int i = 0; i < 200; ++i)
        last = valueOf(store->add(textCopy("текст " + randomText(random, 2'000))));
    REQUIRE(store->setPinned(last, true));
    REQUIRE(store->erase(valueOf(store->remove({valueOf(store->add(textCopy("erased")))}))));
    REQUIRE(valueOf(store->isRewriteDue()));
    return store;
}

const QList<RewriteStep> allSteps{RewriteStep::Copied, RewriteStep::Checked, RewriteStep::Synced,
                                  RewriteStep::LeavingLog, RewriteStep::LogLeft, RewriteStep::Closed,
                                  RewriteStep::Renamed, RewriteStep::Reopened};

qsizetype foundTexts(HistoryStore& store)
{
    Query query;
    query.words = "текст";
    return listed(store, query).size();
}

} // namespace

TEST_CASE("Stale copies are gone after a rewrite")
{
    // Rows move between pages while entries come and go, and SQLite leaves copies of them behind.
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
    const QList<EntrySummary> before = listed(*store);
    REQUIRE(before.size() == present.size());

    REQUIRE(store->rewrite());

    const QByteArray bytes = file.allBytes();
    QByteArrayList left;
    for (const QByteArray& mark : erased) {
        if (bytes.contains(mark))
            left << mark;
    }
    CHECK(left == QByteArrayList());
    CHECK(listed(*store) == before);
    Query query;
    query.words = QString::fromLatin1(present.constFirst().second);
    CHECK(listed(*store, query).size() == 1);
    CHECK(file.names() == ordinaryNames);
}

TEST_CASE("Rewrite only when due")
{
    const HistoryFile file;
    auto store = file.open();
    const qint64 id = valueOf(store->add(formattedCopy("words", "<b>words</b>")));
    CHECK_FALSE(valueOf(store->isRewriteDue()));

    SECTION("after an erase")
    {
        const qint64 deletion = valueOf(store->remove({id}));
        CHECK_FALSE(valueOf(store->isRewriteDue()));
        REQUIRE(store->erase(deletion));
    }
    SECTION("after replaced formatting")
    {
        REQUIRE(store->add(formattedCopy("words", "<i>words</i>")));
    }
    CHECK(valueOf(store->isRewriteDue()));

    store.reset(); // it stays due over a restart
    store = file.open();
    CHECK(valueOf(store->isRewriteDue()));
    CHECK(store->rewrite());
    CHECK_FALSE(valueOf(store->isRewriteDue()));

    // Nothing is due: the file stays as it is.
    const QByteArray bytes = file.allBytes();
    CHECK(store->rewrite());
    CHECK((file.allBytes() == bytes));
}

TEST_CASE("Undo survives a rewrite")
{
    const HistoryFile file;
    const auto store = filled(file);
    const QList<EntrySummary> before = listed(*store);
    const qint64 deletion = valueOf(store->remove({before[0].id, before[5].id}));
    Database& db = StoreAccess::database(*store);
    const auto settings = [&] {
        QStringList values;
        for (const char* name : {"journal_mode", "synchronous", "auto_vacuum", "secure_delete", "foreign_keys", "temp_store",
                                 "busy_timeout", "user_version", "application_id"}) {
            Statement row = db.prepare((QByteArray("PRAGMA ") + name).constData());
            REQUIRE(row.step());
            values << name + ("=" + row.text(0));
        }
        return values;
    };
    const QStringList settingsBefore = settings();
    REQUIRE(settingsBefore.contains("journal_mode=wal"));

    REQUIRE(store->rewrite());

    CHECK(settings() == settingsBefore);
    CHECK(listed(*store).size() == before.size() - 2);
    CHECK(valueOf(store->restore(deletion)) == 2);
    CHECK(listed(*store) == before);
}

TEST_CASE("Killed rewrite loses nothing")
{
    const HistoryFile file;
    const QList<EntrySummary> before = listed(*filled(file));
    const auto checkComplete = [&] {
        const auto store = file.open();
        CHECK(listed(*store) == before);
        CHECK(foundTexts(*store) == before.size());
        CHECK(file.names() == ordinaryNames);
    };
    SECTION("at every step")
    {
        const RewriteStep last = GENERATE(from_range(allSteps));
        CAPTURE(static_cast<int>(last));
        inKilledProcess([&] {
            const auto store = file.open();
            // Something new in the write-ahead log, which must not be lost with it.
            (void)store->setPinned(before[3].id, true);
            StoreAccess::onRewriteStep(*store, [&](RewriteStep step) {
                if (step == last)
                    ::raise(SIGKILL);
            });
            (void)store->rewrite();
        });
        const auto store = file.open();
        CHECK(valueOf(store->entry(before[3].id)).summary.pinned);
        REQUIRE(store->setPinned(before[3].id, false));
        CHECK(valueOf(store->isRewriteDue()) == (last < RewriteStep::Renamed));
        CHECK(listed(*store) == before);
        CHECK(foundTexts(*store) == before.size());
        CHECK(file.names() == ordinaryNames);
    }
    SECTION("at any moment")
    {
        for (int moment = 0; moment < 40; ++moment) {
            const pid_t child = ::fork();
            REQUIRE(child >= 0);
            if (child == 0) {
                const auto store = file.open();
                for (;;) {
                    StoreAccess::database(*store).exec("UPDATE upkeep SET rewrite_due = 1");
                    (void)store->rewrite();
                }
            }
            ::usleep(static_cast<useconds_t>(5'000 + moment * 1'700));
            REQUIRE(::kill(child, SIGKILL) == 0);
            REQUIRE(::waitpid(child, nullptr, 0) == child);
            checkComplete();
        }
    }
}

TEST_CASE("Failed rewrite changes nothing")
{
    const HistoryFile file;
    std::optional<OtherProcess> other;
    std::unique_ptr<HistoryStore> store;
    const QString copy = file.path() + ".rewrite";
    StoreError expected = StoreError::CopyRejected;
    const auto damageCopy = [&](const std::function<void()>& damage) {
        store = filled(file);
        StoreAccess::onRewriteStep(*store, [=](RewriteStep step) {
            if (step == RewriteStep::Copied)
                damage();
        });
    };
    rlimit limit{};
    REQUIRE(::getrlimit(RLIMIT_FSIZE, &limit) == 0);

    SECTION("full disk")
    {
        // No file may grow beyond a limit.
        store = filled(file);
        const rlimit low{200'000, limit.rlim_max};
        ::signal(SIGXFSZ, SIG_IGN);
        REQUIRE(::setrlimit(RLIMIT_FSIZE, &low) == 0);
        expected = StoreError::Failed;
    }
    SECTION("disk error while the copy is synced")
    {
        store = filled(file);
        syncError = EIO;
        expected = StoreError::Failed;
    }
    SECTION("damaged copy")
    {
        damageCopy([=] { overwrite(copy, 40'960, QByteArray(40'960, '\xff')); });
    }
    SECTION("copy with an entry missing")
    {
        damageCopy([=] {
            Database(copy, SQLITE_OPEN_READWRITE).exec("PRAGMA foreign_keys = OFF; DELETE FROM entry WHERE id = 7");
        });
    }
    SECTION("copy that is no history")
    {
        damageCopy([=] { Database(copy, SQLITE_OPEN_READWRITE).exec("PRAGMA application_id = 5"); });
    }
    SECTION("another process has the history open")
    {
        other.emplace(file.path(), "SELECT count(*) FROM entry");
        store = filled(file);
        other->begin();
        expected = StoreError::Busy;
    }
    const QList<EntrySummary> before = listed(*store);

    const auto failed = store->rewrite();
    REQUIRE(::setrlimit(RLIMIT_FSIZE, &limit) == 0);
    syncError = 0;

    CHECK(errorOf(failed) == expected);
    CHECK(valueOf(store->isRewriteDue()));
    CHECK(listed(*store) == before);
    CHECK_FALSE(QFileInfo::exists(copy));

    if (other)
        other->finish();
    StoreAccess::onRewriteStep(*store, {});
    CHECK(store->rewrite());
    CHECK_FALSE(valueOf(store->isRewriteDue()));
    CHECK(listed(*store) == before);
    CHECK(file.names() == ordinaryNames);
}

TEST_CASE("Another program writes just before the exchange")
{
    const HistoryFile file;
    const auto store = filled(file);
    const QList<EntrySummary> before = listed(*store);
    std::optional<Database> other;
    StoreAccess::onRewriteStep(*store, [&](RewriteStep step) {
        if (step != RewriteStep::LogLeft)
            return;
        other.emplace(file.path(), SQLITE_OPEN_READWRITE);
        SECTION("finished") { other->exec("UPDATE entry SET pinned = 1 WHERE id = 7"); }
        SECTION("not finished") { other->exec("BEGIN; UPDATE entry SET pinned = 1 WHERE id = 7"); }
    });

    CHECK(errorOf(store->rewrite()) == StoreError::Busy);
    if (sqlite3_get_autocommit(other->handle()) == 0)
        other->exec("COMMIT");
    other.reset();

    CHECK(valueOf(store->entry(7)).summary.pinned);
    CHECK(listed(*store).size() == before.size());
    CHECK(valueOf(store->isRewriteDue()));
}

TEST_CASE("Syncing in pieces is not supported")
{
    const HistoryFile file;
    const auto store = filled(file);
    syncError = ENOSYS;
    const auto result = store->rewrite();
    syncError = 0;
    CHECK(result);
}

TEST_CASE("Rewrite repairs a damaged search index")
{
    // In the middle of the index, where neither opening nor most searches meet it.
    const HistoryFile file;
    const auto store = filled(file);
    const QList<EntrySummary> before = listed(*store);
    Database& db = StoreAccess::database(*store);
    db.exec("UPDATE entry_search_data SET block = zeroblob(length(block)) WHERE id = (SELECT id FROM entry_search_data"
            " WHERE id > 10 ORDER BY id LIMIT 1 OFFSET (SELECT count(*) / 2 FROM entry_search_data))");
    const char* const checkIndex = "INSERT INTO entry_search(entry_search, rank) VALUES ('integrity-check', 1)";
    REQUIRE_THROWS(db.exec(checkIndex));

    CHECK(store->rewrite());

    CHECK_FALSE(valueOf(store->isRewriteDue()));
    CHECK_NOTHROW(db.exec(checkIndex));
    CHECK(listed(*store) == before);
    CHECK(foundTexts(*store) == before.size());
    CHECK(file.names() == ordinaryNames);
}

TEST_CASE("History that cannot be opened after a rewrite")
{
    const HistoryFile file;
    const auto store = filled(file);
    const QList<EntrySummary> before = listed(*store);
    const QString away = file.path() + ".away";
    StoreError expected = StoreError::NoAccess;
    StoreAccess::onRewriteStep(*store, [&](RewriteStep step) {
        if (step != RewriteStep::Renamed)
            return;
        SECTION("no access") { setMode(file.path(), 0); }
        SECTION("missing") { REQUIRE(QFile::rename(file.path(), away)); }
        SECTION("damaged")
        {
            REQUIRE(QFile::copy(file.path(), away));
            overwrite(file.path(), 100, QByteArray(3'996, '\xff'));
            expected = StoreError::Damaged;
        }
        SECTION("empty")
        {
            REQUIRE(QFile::copy(file.path(), away));
            REQUIRE(QFile::resize(file.path(), 0));
            expected = StoreError::Damaged;
        }
    });

    // In two steps, because the rewrite sets what is expected.
    const StoreError error = errorOf(store->rewrite());
    CHECK(error == expected);
    CHECK_FALSE(store->page({}, 10));
    CHECK_FALSE(store->add(textCopy("too early")));

    if (QFileInfo::exists(away)) {
        QFile::remove(file.path());
        REQUIRE(QFile::rename(away, file.path()));
    }
    setMode(file.path(), 0600);
    CHECK(listed(*store) == before);
    CHECK(store->add(textCopy("in time")));
}

TEST_CASE("Copy during a rewrite is saved")
{
    const HistoryFile file;
    auto store = filled(file);
    qsizetype entries = listed(*store).size();
    int stopped = 0, finished = 0;
    const auto addAndCheck = [&] {
        REQUIRE(store->add(textCopy(QStringLiteral("копия %1").arg(entries))));
        ++entries;
        REQUIRE(listed(*store).size() == entries);
    };
    SECTION("asked before it begins")
    {
        std::stop_source stop;
        stop.request_stop();
        CHECK(errorOf(store->rewrite(stop.get_token())) == StoreError::Interrupted);
        CHECK(valueOf(store->isRewriteDue()));
        addAndCheck();
        CHECK(store->rewrite()); // the request does not reach a later rewrite
    }
    SECTION("asked at any moment")
    {
        // On a busy computer none is done after 60 ms; then the moments go on, further and further apart.
        for (int moment = 0; moment < 60 || (finished == 0 && moment < 5'000); moment += 1 + moment / 60 * moment / 4) {
            StoreAccess::database(*store).exec("UPDATE upkeep SET rewrite_due = 1");
            std::stop_source stop;
            std::jthread window([&] {
                ::usleep(static_cast<useconds_t>(moment * 1'000));
                stop.request_stop();
            });
            const auto result = store->rewrite(stop.get_token());
            if (result) {
                ++finished;
            } else {
                REQUIRE(result.error() == StoreError::Interrupted);
                REQUIRE(valueOf(store->isRewriteDue()));
                ++stopped;
            }
            addAndCheck();
        }
        CHECK(stopped > 0);
        CHECK(finished > 0);
    }
    SECTION("asked at every step")
    {
        for (const RewriteStep last : allSteps) {
            StoreAccess::database(*store).exec("UPDATE upkeep SET rewrite_due = 1");
            std::stop_source stop;
            StoreAccess::onRewriteStep(*store, [&](RewriteStep step) {
                if (step == last)
                    stop.request_stop();
            });
            const auto result = store->rewrite(stop.get_token());
            CHECK(result.ok() == (last > RewriteStep::Synced)); // the exchange itself is not stopped
            addAndCheck();
        }
    }
    store.reset();
    store = file.open();
    CHECK(listed(*store).size() == entries);
    CHECK(file.names() == ordinaryNames);
}
