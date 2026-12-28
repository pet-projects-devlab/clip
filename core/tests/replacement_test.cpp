#include "history_fixture.hpp"

#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

using namespace clip;
using namespace clip::test;

namespace {

const QByteArray secret = "zqxwvj";

// Texts, one of them pinned, and something that is only in the write-ahead log.
void fill(const HistoryFile& file, int entries = 20)
{
    const auto store = file.open();
    for (int i = 0; i < entries; ++i)
        REQUIRE(store->add(textCopy(QString::fromLatin1(secret) + QString::number(i))));
    REQUIRE(store->setPinned(1, true));
}

void damage(const QString& path)
{
    overwrite(path, 100, QByteArray(3'996, '\xff'));
}

// Two damaged histories that Clip has kept, one of them with a log.
void addKeptFiles(const HistoryFile& file)
{
    for (const char* name : {"/history.damaged-20261201-101112.db", "/history.damaged-20261201-101112.db-wal",
                             "/history.damaged-20261202-101112-2.db"}) {
        QFile kept(file.folder() + QString::fromLatin1(name));
        REQUIRE(kept.open(QIODevice::WriteOnly));
        REQUIRE(kept.write(secret.repeated(1'000)) > 0);
    }
}

void overwriteReplaced(const HistoryFile& file)
{
    for (const QString& old : HistoryStore::replacedFiles(file.path()))
        CHECK(HistoryStore::overwrite(old));
    CHECK(HistoryStore::replacedFiles(file.path()).isEmpty());
}

const QStringList ordinaryNames{"history.db", "history.db-shm", "history.db-wal"};

void checkEmptyAndUsable(const HistoryFile& file, HistoryStore& store)
{
    CHECK(valueOf(store.count({})) == 0);
    CHECK(valueOf(store.waiting()).entries == 0);
    REQUIRE(store.add(textCopy("new")));
    CHECK(listed(store).size() == 1);
    CHECK(file.names() == ordinaryNames);
    CHECK_FALSE(file.allBytes().contains(secret));
    for (const QString& name : file.names())
        CHECK(modeOf(file.folder() + '/' + name) == 0600);
}

const QList<ReplacementStep> allSteps{ReplacementStep::NewMade,  ReplacementStep::LogLeft,     ReplacementStep::OldMoved,
                                      ReplacementStep::LogMoved, ReplacementStep::KeptMoved,   ReplacementStep::NewInPlace};

struct AtReplacementStep {
    explicit AtReplacementStep(std::function<void(ReplacementStep)> action) { StoreAccess::onReplacementStep(std::move(action)); }
    ~AtReplacementStep() { StoreAccess::onReplacementStep({}); }
};

} // namespace

TEST_CASE("Old file is overwritten")
{
    const HistoryFile file;
    fill(file);
    addKeptFiles(file);
    QStringList second; // names of the same files elsewhere
    for (const QString& name : file.names()) {
        second << file.folder() + "/../second-" + name;
        REQUIRE(::link(QFile::encodeName(file.folder() + '/' + name).constData(), QFile::encodeName(second.last()).constData()) == 0);
    }
    const auto opened = HistoryStore::startEmpty(file.path());
    REQUIRE(opened);

    CHECK(HistoryStore::replacedFiles(file.path()).size() == 4);
    for (const QString& old : HistoryStore::replacedFiles(file.path()))
        CHECK(modeOf(old) == 0600);
    overwriteReplaced(file);

    checkEmptyAndUsable(file, *opened.value().store);
    for (const QString& name : second)
        CHECK_FALSE(bytesOf(name).contains(secret));
}

TEST_CASE("Overwriting can be stopped and goes on")
{
    const HistoryFile file;
    fill(file, 3);
    REQUIRE(HistoryStore::startEmpty(file.path()));
    const QString old = HistoryStore::replacedFiles(file.path()).constFirst();
    std::stop_source stop;
    stop.request_stop();
    CHECK(errorOf(HistoryStore::overwrite(old, stop.get_token())) == StoreError::Interrupted);
    CHECK(HistoryStore::replacedFiles(file.path()) == QStringList{old});
    overwriteReplaced(file);
}

TEST_CASE("Link in place of an old file is not followed")
{
    const HistoryFile file;
    fill(file, 1);
    const QString other = file.folder() + "/../other";
    QFile target(other);
    REQUIRE(target.open(QIODevice::WriteOnly));
    REQUIRE(target.write("precious") == 8);
    target.close();
    const QString link = file.path() + ".erasing-7";
    REQUIRE(QFile::link(other, link));

    CHECK_FALSE(HistoryStore::overwrite(link));

    CHECK(bytesOf(other) == "precious");
}

TEST_CASE("Deleting everything is interrupted")
{
    const HistoryFile file;
    SECTION("at every step")
    {
        const ReplacementStep last = GENERATE(from_range(allSteps));
        const bool isDamaged = GENERATE(false, true);
        CAPTURE(static_cast<int>(last), isDamaged);
        fill(file);
        addKeptFiles(file);
        if (isDamaged)
            damage(file.path());
        inKilledProcess([&] {
            StoreAccess::onReplacementStep([&](ReplacementStep step) {
                if (step == last)
                    ::raise(SIGKILL);
            });
            (void)HistoryStore::startEmpty(file.path());
        });
        const auto store = file.open();
        if (last < ReplacementStep::OldMoved) {
            CHECK(valueOf(store->count({})) == (isDamaged ? 0 : 20)); // a damaged one is put aside at opening, as always
            CHECK(HistoryStore::replacedFiles(file.path()).isEmpty());
        } else {
            overwriteReplaced(file);
            checkEmptyAndUsable(file, *store);
        }
    }
    SECTION("while overwriting")
    {
        fill(file);
        REQUIRE(HistoryStore::startEmpty(file.path()));
        const QString old = HistoryStore::replacedFiles(file.path()).constFirst();
        REQUIRE(QFile::resize(old, 40'000'000));
        const pid_t child = ::fork();
        REQUIRE(child >= 0);
        if (child == 0) {
            (void)HistoryStore::overwrite(old);
            ::_exit(0);
        }
        ::usleep(10'000);
        REQUIRE(::kill(child, SIGKILL) == 0);
        REQUIRE(::waitpid(child, nullptr, 0) == child);
        const auto store = file.open();
        overwriteReplaced(file);
        checkEmptyAndUsable(file, *store);
    }
}

TEST_CASE("Everything of a damaged history is deleted")
{
    const HistoryFile file;
    fill(file);
    damage(file.path());

    const auto opened = HistoryStore::startEmpty(file.path());

    REQUIRE(opened);
    CHECK_FALSE(opened.value().damagedFile);
    CHECK_FALSE(HistoryStore::replacedFiles(file.path()).isEmpty());
    overwriteReplaced(file);
    checkEmptyAndUsable(file, *opened.value().store);
}

TEST_CASE("Deleting everything fails")
{
    const HistoryFile file;
    std::optional<OtherProcess> other;
    StoreError expected = StoreError::Failed;
    std::function<void()> repair;
    std::optional<AtReplacementStep> atStep;
    SECTION("no new file can be made")
    {
        fill(file);
        setMode(file.folder(), 0500);
        expected = StoreError::NoAccess;
        repair = [&] { setMode(file.folder(), 0700); };
    }
    SECTION("another process has the history open")
    {
        other.emplace(file.path(), "SELECT count(*) FROM entry");
        fill(file);
        other->begin();
        expected = StoreError::Busy;
        repair = [&] { other->finish(); };
    }
    SECTION("a renaming fails")
    {
        fill(file);
        const ReplacementStep failing = GENERATE(ReplacementStep::LogLeft, ReplacementStep::OldMoved, ReplacementStep::LogMoved);
        CAPTURE(static_cast<int>(failing));
        atStep.emplace([failing](ReplacementStep step) {
            if (step == failing)
                throw StoreError::Failed;
        });
        repair = [&] { atStep.reset(); };
    }

    const auto failed = HistoryStore::startEmpty(file.path());

    CHECK(errorOf(failed) == expected);
    repair();
    {
        const auto store = file.open();
        CHECK(valueOf(store->count({})) == 20);
        CHECK(HistoryStore::replacedFiles(file.path()).isEmpty());
    }
    const auto opened = HistoryStore::startEmpty(file.path());
    REQUIRE(opened);
    overwriteReplaced(file);
    checkEmptyAndUsable(file, *opened.value().store);
}

TEST_CASE("Only a history of Clip is replaced")
{
    const HistoryFile file;
    fill(file);
    StoreError expected = StoreError::NewerVersion;
    const char* change = "PRAGMA user_version = 99";
    SECTION("made by a newer Clip") {}
    SECTION("of another program")
    {
        change = "PRAGMA application_id = 5";
        expected = StoreError::NotClipHistory;
    }
    Database(file.path(), SQLITE_OPEN_READWRITE).exec(change);
    const QByteArray before = bytesOf(file.path());

    CHECK(errorOf(HistoryStore::startEmpty(file.path())) == expected);

    CHECK((bytesOf(file.path()) == before));
    CHECK(HistoryStore::replacedFiles(file.path()).isEmpty());
}

TEST_CASE("Old files of an earlier deletion keep their names")
{
    const HistoryFile file;
    fill(file);
    REQUIRE(HistoryStore::startEmpty(file.path()));
    const QStringList first = HistoryStore::replacedFiles(file.path());
    fill(file);
    REQUIRE(HistoryStore::startEmpty(file.path()));
    const QStringList both = HistoryStore::replacedFiles(file.path());
    CHECK(both.size() == first.size() + 1);
    overwriteReplaced(file);
    checkEmptyAndUsable(file, *file.open());
}
