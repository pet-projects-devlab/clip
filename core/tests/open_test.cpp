#include "history_fixture.hpp"

using namespace clip;
using namespace clip::test;

namespace {

void insertEntry(HistoryStore& store, const QString& title)
{
    StoreAccess::database(store).run(
        "INSERT INTO entry(position, first_copied_at, last_copied_at, type, formatted, title, size, identity)"
        " SELECT ifnull(max(position), 0) + 1, 1, 1, 1, 0, ?, 0, x'00' FROM entry",
        title);
}

QStringList titles(HistoryStore& store)
{
    Statement rows = StoreAccess::database(store).prepare("SELECT title FROM entry ORDER BY position");
    QStringList result;
    while (rows.step())
        result << rows.text(0);
    return result;
}

qint64 version(HistoryStore& store)
{
    return StoreAccess::database(store).number("PRAGMA user_version");
}

SchemaSteps withStep(SchemaStep step)
{
    SchemaSteps steps = schemaSteps();
    steps.push_back(std::move(step));
    return steps;
}

const QString first = QStringLiteral("первая");

} // namespace

TEST_CASE("New history is private")
{
    const HistoryFile file;
    const mode_t before = ::umask(0);
    const auto store = file.open();
    insertEntry(*store, first);
    ::umask(before);

    CHECK(modeOf(file.folder()) == 0700);
    CHECK(file.names() == QStringList{"history.db", "history.db-shm", "history.db-wal"});
    for (const QString& name : file.names())
        CHECK(modeOf(file.folder() + '/' + name) == 0600);

    // The file can shrink later only if this was set when it was created.
    CHECK(StoreAccess::database(*store).number("PRAGMA auto_vacuum") == 2);
}

TEST_CASE("Wide permissions are tightened")
{
    const HistoryFile file;
    insertEntry(*file.open(), first);
    setMode(file.folder(), 0755);
    setMode(file.path(), 0644);

    const auto store = file.open();

    CHECK(modeOf(file.folder()) == 0700);
    CHECK(modeOf(file.path()) == 0600);
    CHECK(titles(*store) == QStringList{first});
}

TEST_CASE("Default place follows the data folder setting")
{
    const QByteArray before = qgetenv("XDG_DATA_HOME");
    qputenv("XDG_DATA_HOME", "/somewhere/data");
    CHECK(defaultHistoryPath() == QStringLiteral("/somewhere/data/clip/history.db"));
    qunsetenv("XDG_DATA_HOME");
    CHECK(defaultHistoryPath() == QDir::homePath() + QStringLiteral("/.local/share/clip/history.db"));
    if (!before.isNull())
        qputenv("XDG_DATA_HOME", before);
}

TEST_CASE("Older history is upgraded")
{
    const HistoryFile file;
    insertEntry(*file.open(), first);

    const auto store = file.open(withStep([](Database& db) { db.exec("ALTER TABLE entry ADD COLUMN note TEXT"); }));

    CHECK(version(*store) == 2);
    CHECK(titles(*store) == QStringList{first});
    CHECK(StoreAccess::database(*store).number("SELECT count(*) FROM pragma_table_info('entry') WHERE name = 'note'") == 1);
}

TEST_CASE("Failed upgrade changes nothing")
{
    const HistoryFile file;
    insertEntry(*file.open(), first);

    const auto failed = StoreAccess::open(file.path(), withStep([](Database& db) {
        db.exec("DELETE FROM entry");
        db.exec("not SQL");
    }));

    REQUIRE_FALSE(failed);
    CHECK(failed.error() == StoreError::Failed);
    const auto store = file.open();
    CHECK(version(*store) == 1);
    CHECK(titles(*store) == QStringList{first});
}

TEST_CASE("History from a newer Clip is refused")
{
    const HistoryFile file;
    StoreAccess::database(*file.open()).exec("PRAGMA user_version = 2");
    setMode(file.path(), 0644);
    const QByteArray bytes = bytesOf(file.path());

    const auto refused = HistoryStore::open(file.path());

    REQUIRE_FALSE(refused);
    CHECK(refused.error() == StoreError::NewerVersion);
    CHECK(bytesOf(file.path()) == bytes);
    CHECK(modeOf(file.path()) == 0644);
    CHECK(file.names() == QStringList{"history.db"});
}

TEST_CASE("Foreign database is refused")
{
    const HistoryFile file;
    REQUIRE(QDir().mkpath(file.folder()));
    Database(file.path(), SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE).exec("CREATE TABLE notes(text)");
    setMode(file.path(), 0644);
    const QByteArray bytes = bytesOf(file.path());

    const auto refused = HistoryStore::open(file.path());

    REQUIRE_FALSE(refused);
    CHECK(refused.error() == StoreError::NotClipHistory);
    CHECK(bytesOf(file.path()) == bytes);
    CHECK(modeOf(file.path()) == 0644);
    CHECK(file.names() == QStringList{"history.db"});
}

TEST_CASE("No access to the folder")
{
    const HistoryFile file;
    REQUIRE(::geteuid() != 0); // root may write everywhere
    SECTION("the folder cannot be created")
    {
        const QString parent = QFileInfo(file.folder()).path();
        setMode(parent, 0500);
        const auto refused = HistoryStore::open(file.path());
        setMode(parent, 0700);
        REQUIRE_FALSE(refused);
        CHECK(refused.error() == StoreError::NoAccess);
        CHECK_FALSE(QFileInfo::exists(file.folder()));
    }
    SECTION("not even the folder above can be created")
    {
        const QString parent = QFileInfo(file.folder()).path();
        setMode(parent, 0500);
        const auto refused = HistoryStore::open(parent + "/share/clip/history.db");
        setMode(parent, 0700);
        REQUIRE_FALSE(refused);
        CHECK(refused.error() == StoreError::NoAccess);
        CHECK(QDir(parent).isEmpty());
    }
    SECTION("the file cannot be created")
    {
        REQUIRE(QDir().mkpath(file.folder()));
        setMode(file.folder(), 0500);
        const auto refused = HistoryStore::open(file.path());
        setMode(file.folder(), 0700);
        REQUIRE_FALSE(refused);
        CHECK(refused.error() == StoreError::NoAccess);
        CHECK(file.names().isEmpty());
    }
    SECTION("the file cannot be read")
    {
        insertEntry(*file.open(), first);
        setMode(file.path(), 0);
        const auto refused = HistoryStore::open(file.path());
        setMode(file.path(), 0600);
        REQUIRE_FALSE(refused);
        CHECK(refused.error() == StoreError::NoAccess);
        CHECK(titles(*file.open()) == QStringList{first});
    }
}

TEST_CASE("Opening does not wait for the erasing")
{
    // Something keeps the leftovers of the last session from being erased, here another process.
    const HistoryFile file;
    OtherProcess writer(file.path(), "BEGIN IMMEDIATE");
    qint64 deletion = 0;
    {
        const auto store = file.open();
        REQUIRE(store->add(textCopy("останется")));
        deletion = valueOf(store->remove({valueOf(store->add(textCopy("исчезнет")))}));
    }
    writer.begin();
    const auto store = file.open();
    CHECK(listed(*store).size() == 1);
    writer.finish();

    CHECK(valueOf(store->restore(deletion)) == 0); // undo has ended all the same
    CHECK(store->erase(valueOf(store->remove({}))));
    CHECK_FALSE(file.allBytes().contains(QStringLiteral("исчезнет").toUtf8()));
    CHECK(listed(*store).size() == 1);
}

TEST_CASE("Second opening leaves the locks alone")
{
    // Closing any descriptor of a file drops the process's locks on it; without them another process
    // would remove the write-ahead log when it closes the history.
    const HistoryFile file;
    OtherProcess other(file.path(), "SELECT count(*) FROM entry");
    const auto store = file.open();
    (void)file.open();
    other.begin();
    other.finish();
    REQUIRE(store->add(textCopy("saved later")));
    CHECK(file.allBytes().contains("saved later"));
}

TEST_CASE("Killed process loses nothing")
{
    const HistoryFile file;
    SECTION("after a save")
    {
        inKilledProcess([&] {
            const auto store = file.open();
            insertEntry(*store, first);
            ::raise(SIGKILL);
        });
        CHECK(QFileInfo(file.path() + QStringLiteral("-wal")).size() > 0);
        CHECK(titles(*file.open()) == QStringList{first});
    }
    SECTION("after a save, before an upgrade")
    {
        inKilledProcess([&] {
            const auto store = file.open();
            insertEntry(*store, first);
            ::raise(SIGKILL);
        });
        const auto store = file.open(withStep([](Database& db) { db.exec("CREATE TABLE extra(a)"); }));
        CHECK(version(*store) == 2);
        CHECK(titles(*store) == QStringList{first});
    }
    SECTION("right after creating the history")
    {
        // The second step runs when version 1 is written, but still only in the write-ahead log.
        inKilledProcess([&] { (void)StoreAccess::open(file.path(), withStep([](Database&) { ::raise(SIGKILL); })); });
        const auto store = file.open();
        CHECK(version(*store) == 1);
        insertEntry(*store, first);
        CHECK(titles(*store) == QStringList{first});
    }
    SECTION("before anything was written")
    {
        REQUIRE(QDir().mkpath(file.folder()));
        QFile empty(file.path());
        REQUIRE(empty.open(QIODevice::WriteOnly));
        empty.close();
        CHECK(version(*file.open()) == 1);
    }
}
