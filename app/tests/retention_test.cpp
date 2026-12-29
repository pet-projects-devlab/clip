#include "file_fixture.hpp"
#include "made_up_copies.hpp"
#include "recording_window_fixture.hpp"
#include "retention.hpp"

#include <QDateTime>
#include <QFileInfo>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QThread>

#include <catch2/generators/catch_generators.hpp>

#include <sys/stat.h>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

constexpr qint64 minute = 60'000;

// A service on a history of its own, with everything it tells about erasing.
class Erasing {
public:
    explicit Erasing(const std::function<void(HistoryStore&)>& fill)
    {
        prepare(file, [&](HistoryStore& store) {
            StoreAccess::database(store).exec("PRAGMA synchronous = OFF");
            fill(store);
        });
        create();
    }
    void create()
    {
        service = std::make_unique<HistoryService>(file.path());
        QObject::connect(service.get(), &HistoryService::waitingChanged, service.get(), [this](const Overview& now) { overviews << now; });
        QObject::connect(service.get(), &HistoryService::eraseFailed, service.get(), [this](StoreError error) { failures << error; });
        bool isOpen = false;
        service->open(service.get(), [&](const Result<Opening>& result) { isOpen = result.ok(); });
        REQUIRE(eventually([&] { return isOpen && !overviews.isEmpty(); }));
    }
    // Waits for the answer of a request with one number.
    template <class Request>
    qint64 number(Request request)
    {
        std::optional<qint64> answer;
        request([&](const Result<qint64>& result) { answer = valueOf(result); });
        REQUIRE(eventually([&] { return answer.has_value(); }, 20'000));
        return *answer;
    }
    // The same for one that hides entries, and for the overview that follows it.
    template <class Request>
    qint64 hidden(Request request)
    {
        const qsizetype known = overviews.size();
        const qint64 answer = number(request);
        REQUIRE((answer == 0 || eventually([&] { return overviews.size() > known; })));
        return answer;
    }
    qint64 clear(const HistoryStore::Range& range = {})
    {
        return hidden([&](auto callback) { service->clear(range, service.get(), callback); });
    }
    qint64 keep(qint64 entries)
    {
        KeepRules rules;
        rules.entries = entries;
        return hidden([&](auto callback) { service->applyLimits(rules, 1, service.get(), callback); });
    }
    [[nodiscard]] bool isNothingLeft() const
    {
        return !overviews.isEmpty() && overviews.last().waiting.entries == 0 && !overviews.last().waiting.isCleanUpLeft;
    }
    ino_t inode() const
    {
        struct stat info {};
        REQUIRE(::stat(QFile::encodeName(file.path()).constData(), &info) == 0);
        return info.st_ino;
    }

    HistoryFile file;
    std::unique_ptr<HistoryService> service;
    QList<Overview> overviews;
    QList<StoreError> failures;
};

void fill(HistoryStore& store, int count, const QString& name = QStringLiteral("old"), qint64 copiedAtMs = 1)
{
    for (int i = 1; i <= count; ++i)
        REQUIRE(store.add(textCopy(QStringLiteral("%1 %2").arg(name).arg(i), copiedAtMs)));
}

// Stops the store's thread in the middle of its next commit until the test lets it go.
class CommitGate {
public:
    explicit CommitGate(HistoryService& service)
    {
        std::binary_semaphore installed(0);
        service.occupy([&installed, state = m_state](HistoryStore* store) {
            sqlite3_commit_hook(StoreAccess::database(*store).handle(), [](void* data) {
                auto* state = static_cast<State*>(data);
                if (!std::exchange(state->isUsed, true)) {
                    state->reached.release();
                    state->goOn.acquire();
                }
                return 0;
            }, state.get());
            installed.release();
        });
        installed.acquire();
    }
    void wait() { REQUIRE(eventually([&] { return m_state->reached.try_acquire(); }, 20'000)); }
    void letGo() { m_state->goOn.release(); }

private:
    struct State {
        std::binary_semaphore reached{0}, goOn{0};
        bool isUsed = false; // in the store's thread only
    };
    std::shared_ptr<State> m_state = std::make_shared<State>(); // must live as long as the store
};

} // namespace

TEST_CASE("Erasing gets on although interrupted")
{
    // Three times as fast as in life: a copy every second instead of 3 s, and 100 s instead of 5 minutes. Still faster would
    // leave no time for a piece in the build with sanitizers.
    Copies copies;
    Erasing test([&](HistoryStore& store) {
        for (int i = 0; i < 200; ++i)
            REQUIRE(store.add(textCopy(copies.text(5'000))));
    });
    test.service->setErasePace(333, 1'667, 20'000);
    CHECK(test.clear() == 200);
    QElapsedTimer clock;
    clock.start();
    int copied = 0;
    for (; !test.isNothingLeft() && clock.elapsed() < 100'000; ++copied) {
        test.service->add(textCopy(QStringLiteral("new %1").arg(copied), 2), nullptr, {});
        QTest::qWait(1'000);
    }
    CAPTURE(copied, test.overviews.size(), test.overviews.last().waiting.entries);
    CHECK(test.isNothingLeft());
    CHECK(copied > 1);
    CHECK(test.failures.isEmpty());
    test.service.reset();
    CHECK(listed(*test.file.open()).size() == copied);
}

TEST_CASE("Cleared entries are erased first")
{
    Erasing test([](HistoryStore& store) {
        fill(store, 5'000);
        fill(store, 20, "secret", 60 * minute);
    });
    test.service->setErasePace(60'000, 60'000, 60'000);
    CHECK(test.keep(20) == 5'000);
    HistoryStore::Range lastHour;
    lastHour.fromMs = 30 * minute;
    CHECK(test.clear(lastHour) == 20);
    REQUIRE(eventually([&] { return !test.overviews.isEmpty() && test.overviews.last().waiting.entries < 5'000; }));
    bool wereWaiting = false;
    for (const Overview& now : test.overviews) {
        if (now.waiting.cleared == 0)
            continue;
        wereWaiting = true;
        CHECK(now.waiting.entries == 5'000 + now.waiting.cleared);
    }
    CHECK(wereWaiting);
}

TEST_CASE("Many cleared entries go at once")
{
    Erasing test([](HistoryStore& store) {
        for (int i = 0; i < 300; ++i)
            REQUIRE(store.add(textCopy(QStringLiteral("secret %1 ").arg(i) + QString(2'000, u'x'), 60 * minute)));
        fill(store, 50);
    });
    const ino_t before = test.inode();
    HistoryStore::Range range;
    range.fromMs = 30 * minute;
    CHECK(test.clear(range) == 300);
    // The rewrite follows although the user has not been idle for a minute.
    CHECK(eventually([&] { return test.isNothingLeft() && test.inode() != before; }, 20'000));
    test.service.reset();
    CHECK_FALSE(test.file.allBytes().contains("secret"));
    Query query;
    query.words = "old";
    CHECK(listed(*test.file.open(), query).size() == 50);
}

TEST_CASE("Rewrite waits until everything is erased")
{
    Erasing test([](HistoryStore& store) { fill(store, 100); });
    test.service->setErasePace(1'500, 60'000, 60'000);
    test.service->setIdleTime(200);
    const ino_t before = test.inode();
    CHECK(test.keep(50) == 50);
    QTest::qWait(700);
    CHECK(test.inode() == before);
    CHECK(eventually([&] { return test.inode() != before; }, 20'000));
    CHECK(test.isNothingLeft());
}

TEST_CASE("Another history takes the place while entries go")
{
    Erasing test([](HistoryStore& store) { fill(store, 6'000); });
    test.service->setErasePace(100, 60'000, 60'000);
    std::optional<qint64> cleared;
    std::optional<Opening> opening;
    const auto startEmpty = [&] {
        test.service->startEmpty(test.service.get(), [&](const Result<Opening>& result) { opening = valueOf(result); });
        test.service->add(textCopy("new", 1), nullptr, {}); // has a number that an old entry had, too
    };
    const auto clear = [&] {
        test.service->clear({}, test.service.get(), [&](const Result<qint64>& result) { cleared = valueOf(result); });
    };
    std::optional<CommitGate> gate;

    SECTION("between two blocks of the hiding")
    {
        gate.emplace(*test.service);
        clear();
    }
    SECTION("while a piece is erased")
    {
        clear();
        REQUIRE(eventually([&] { return cleared.has_value(); }, 20'000));
        CHECK(*cleared == 6'000);
        gate.emplace(*test.service);
    }
    gate->wait();
    startEmpty();
    gate->letGo();
    REQUIRE(eventually([&] { return cleared.has_value() && opening.has_value() && test.isNothingLeft(); }, 20'000));
    CHECK(opening->isEmptied);
    QTest::qWait(500);
    CHECK(test.failures.isEmpty());
    test.service.reset();
    CHECK(titles(listed(*test.file.open())) == QStringList{"new"});
}

TEST_CASE("Old numbers do not reach a new history")
{
    Erasing test([](HistoryStore& store) { fill(store, 1); });
    test.service->startEmpty(test.service.get(), {});
    test.service->add(textCopy("new", 1), nullptr, {}); // gets the number of the old entry
    std::optional<StoreError> removed, pinned;
    test.service->remove({1}, test.service.get(), [&](const Result<qint64>& result) { removed = errorOf(result); });
    test.service->setPinned(1, true, test.service.get(), [&](const Result<void>& result) { pinned = errorOf(result); });
    REQUIRE(eventually([&] { return removed && pinned; }));
    CHECK(removed == StoreError::NotFound);
    CHECK(pinned == StoreError::NotFound);
    test.service.reset();
    const QList<EntrySummary> left = listed(*test.file.open());
    REQUIRE(left.size() == 1);
    CHECK_FALSE(left.first().pinned);
}

TEST_CASE("Ending finishes a clearing")
{
    Erasing test([](HistoryStore& store) { fill(store, 6'000); });
    Occupied busy(*test.service);
    test.service->clear({}, test.service.get(), {});
    busy.release();
    test.service.reset();
    CHECK(listed(*test.file.open()).isEmpty());
}

TEST_CASE("Ending does not wait for the erasing")
{
    Copies copies;
    Erasing test([&](HistoryStore& store) {
        for (int i = 0; i < 1'000; ++i)
            REQUIRE(store.add(textCopy(copies.text(20'000))));
    });
    test.service->clear({}, test.service.get(), {});
    REQUIRE(eventually([&] { return !test.overviews.isEmpty() && test.overviews.last().waiting.entries > 0; }, 20'000));
    QTest::qWait(GENERATE(0, 100, 300));
    QElapsedTimer clock;
    clock.start();
    test.service.reset();
    CHECK(clock.elapsed() < 1'000);
}

TEST_CASE("Erasing that fails is reported and tried again")
{
    Erasing test([](HistoryStore& store) { fill(store, 30); });
    test.service->setErasePace(50, 60'000, 400);
    test.service->failErasing(StoreError::DiskFull);
    CHECK(test.clear() == 30);
    REQUIRE(eventually([&] { return test.failures.size() == 2; }));
    CHECK(test.failures == QList{StoreError::DiskFull, StoreError::DiskFull});
    test.service->failErasing({});
    CHECK(eventually([&] { return test.isNothingLeft(); }));
}

TEST_CASE("Clearing that fails after the first block")
{
    Erasing test([](HistoryStore& store) { fill(store, 6'000); });
    test.service->setErasePace(60'000, 60'000, 60'000);
    std::binary_semaphore isReady(0);
    test.service->occupy([&](HistoryStore* store) {
        StoreAccess::database(*store).exec("CREATE TEMP TRIGGER no_more BEFORE UPDATE OF deletion ON entry WHEN OLD.id = 5500"
                                           " BEGIN SELECT RAISE(ABORT, 'no'); END");
        isReady.release();
    });
    isReady.acquire();
    std::optional<StoreError> reason;
    int hidings = 0;
    QObject::connect(test.service.get(), &HistoryService::entriesHidden, test.service.get(), [&] { ++hidings; });
    test.service->clear({}, test.service.get(), [&](const Result<qint64>& result) { reason = errorOf(result); });
    REQUIRE(eventually([&] { return reason.has_value(); }, 20'000));
    CHECK(hidings == 1);
    CHECK_FALSE(test.service->hasWaitingChanges());
    std::optional<qint64> total;
    test.service->count({}, test.service.get(), [&](const Result<Counts>& counts) { total = valueOf(counts).total; });
    REQUIRE(eventually([&] { return total.has_value(); }));
    CHECK(*total == 1'000); // what was hidden stays so
}

TEST_CASE("Numbers for the settings")
{
    Erasing test([](HistoryStore& store) {
        fill(store, 10);
        REQUIRE(store.setPinned(valueOf(store.add(textCopy(QString(50'000, u'x')))), true));
    });
    CHECK(test.overviews.last().total == 11);
    CHECK(test.overviews.last().bytes > 50'000);
    CHECK(test.overviews.last().pinnedBytes > 50'000);
    CHECK(test.overviews.last().pinnedBytes < 500'000);
    KeepRules rules;
    rules.entries = 4;
    CHECK(test.number([&](auto callback) { test.service->outdated(rules, 1, test.service.get(), callback); }) == 6);
    CHECK(test.number([&](auto callback) { test.service->inRange({}, test.service.get(), callback); }) == 10);
}

TEST_CASE("History that cannot be emptied stays open")
{
    const HistoryFile file;
    prepare(file, [](HistoryStore& store) { fill(store, 3); });
    OtherProcess other(file.path(), "BEGIN; SELECT count(*) FROM entry");
    other.begin();
    HistoryService service(file.path());
    QList<bool> openings;
    QObject::connect(&service, &HistoryService::opened, &service, [&](const Result<Opening>& result) { openings << valueOf(result).isEmptied; });
    service.open(nullptr, {});
    std::optional<StoreError> reason;
    service.startEmpty(&service, [&](const Result<Opening>& result) { reason = errorOf(result); });
    REQUIRE(eventually([&] { return openings.size() == 2; }, 20'000));
    CHECK(reason == StoreError::Busy);
    CHECK_FALSE(openings.last());
    qint64 total = 0;
    service.count({}, &service, [&](const Result<Counts>& counts) { total = valueOf(counts).total; });
    CHECK(eventually([&] { return total == 3; }));
    other.finish();
}

namespace {

constexpr qint64 day = 24 * 60 * minute;

// A recorder that never comes.
Recording::Settings noRecorder()
{
    Recording::Settings result;
    result.recorder = QStringLiteral("/nonexistent");
    result.adoptMs = 60'000;
    return result;
}

// Everything but the window, with clocks that the test sets. A check comes every 40 ms.
class Retained {
public:
    explicit Retained(const std::function<void(HistoryStore&)>& fill, const KeepRules& rules = {}, int everyMs = 40)
    {
        qputenv("XDG_RUNTIME_DIR", folder.path().toUtf8());
        prepare(file, fill);
        service = std::make_unique<HistoryService>(file.path());
        service->setErasePace(50, 60'000, 100);
        recording = std::make_unique<Recording>(*service, [] { return false; }, noRecorder());
        settings = std::make_unique<Settings>(settingsPath());
        if (rules != KeepRules())
            settings->setKeepRules(rules);
        Retention::Times times;
        times.wallMs = [this] { return wall; };
        times.awakeMs = [this] { return awake; };
        times.bytes = [this] { return bytes; };
        times.everyMs = everyMs;
        retention = std::make_unique<Retention>(*service, recording.get(), *settings, times);
        service->open(service.get(), {});
        REQUIRE(eventually([&] { return retention->overview().has_value(); }));
    }
    QString settingsPath() const { return folder.path() + "/config/clip.conf"; }
    // Time goes by, awake or asleep, and at least one check follows.
    void pass(qint64 ms)
    {
        wall += ms;
        awake += ms;
        QTest::qWait(130);
    }
    QStringList titles()
    {
        QStringList result;
        std::binary_semaphore done(0);
        service->occupy([&](HistoryStore* store) {
            result = test::titles(listed(*store));
            done.release();
        });
        done.acquire();
        return result;
    }

    QTemporaryDir folder;
    HistoryFile file;
    qint64 wall = QDateTime::currentMSecsSinceEpoch();
    qint64 awake = 1'000'000;
    qint64 bytes = 1'000;
    std::unique_ptr<HistoryService> service;
    std::unique_ptr<Recording> recording;
    std::unique_ptr<Settings> settings;
    std::unique_ptr<Retention> retention;
};

const qint64 startedAt = QDateTime::currentMSecsSinceEpoch();

std::function<void(HistoryStore&)> entriesOfDays(const QList<int>& days)
{
    return [=](HistoryStore& store) {
        for (const int age : days)
            REQUIRE(store.add(textCopy(QStringLiteral("%1 days").arg(age), startedAt - age * day - minute)));
    };
}

} // namespace

TEST_CASE("Nothing goes by default")
{
    Retained test(entriesOfDays({3'650, 400, 100, 0}));
    for (int i = 0; i < 5; ++i)
        test.pass(day);
    CHECK(test.titles().size() == 4);
    CHECK_FALSE(test.retention->largeSize());
}

TEST_CASE("Clock that jumps ahead")
{
    Retained test(entriesOfDays({31, 20, 1}), {.days = 30});
    test.pass(10 * minute);
    const QStringList kept{"1 days", "20 days"};
    REQUIRE(test.titles() == kept);

    test.wall += 730 * day;
    for (int i = 0; i < 3; ++i) {
        test.pass(10 * minute);
        CHECK(test.titles() == kept);
    }
    test.wall -= 730 * day;
    for (int i = 0; i < 9; ++i)
        test.pass(10 * minute);
    CHECK(test.titles() == kept);

    // The rules hold again.
    test.pass(11 * day);
    CHECK(test.titles() == QStringList{"1 days"});
}

TEST_CASE("Other limits hold while those of age rest")
{
    Retained test(entriesOfDays({20, 10, 1}), {.days = 30, .entries = 2});
    test.wall += 730 * day;
    test.pass(10 * minute);
    CHECK(test.titles() == QStringList{"1 days", "10 days"});
    // The user has seen the number and agreed.
    test.wall -= 730 * day;
    test.pass(10 * minute);
    test.retention->setKeepRules({.days = 5});
    CHECK(eventually([&] { return test.titles() == QStringList{"1 days"}; }));
}

TEST_CASE("Computer was asleep")
{
    Retained test(entriesOfDays({0}), {.days = 1});
    test.pass(10 * minute);
    REQUIRE(test.titles().size() == 1);
    test.pass(3 * day);
    CHECK(test.titles().isEmpty());
}

TEST_CASE("Age does not count right after the start")
{
    CHECK(Retention::Times().everyMs == 600'000); // which is a second here
    Retained test(entriesOfDays({31, 1}), {.days = 30}, 1'000);
    QTest::qWait(300);
    CHECK(test.titles().size() == 2);
    CHECK(eventually([&] { return test.titles() == QStringList{"1 days"}; }));
}

TEST_CASE("Erasing cannot write")
{
    Retained test(entriesOfDays({3, 2, 1}));
    test.service->failErasing(StoreError::DiskFull);
    test.retention->clear({});
    REQUIRE(eventually([&] { return test.retention->erasingTrouble() == StoreError::DiskFull; }));
    CHECK(test.titles().isEmpty());
    CHECK(test.retention->overview()->waiting.entries == 3);
    QTest::qWait(300);
    CHECK(test.retention->erasingTrouble() == StoreError::DiskFull);

    test.service->failErasing({});
    CHECK(eventually([&] { return test.retention->overview()->waiting.entries == 0; }));
    CHECK_FALSE(test.retention->erasingTrouble());
    CHECK_FALSE(test.file.allBytes().contains("2 days"));
}

TEST_CASE("Clearing that fails can be started again")
{
    Retained test(entriesOfDays({3, 2, 1}));
    test.service->failNext(StoreError::DiskFull);
    test.retention->clear({});
    REQUIRE(eventually([&] { return test.retention->clearingTrouble() == StoreError::DiskFull; }));
    CHECK(test.titles().size() == 3);
    test.retention->clear({});
    CHECK_FALSE(test.retention->clearingTrouble());
    CHECK(eventually([&] { return test.titles().isEmpty(); }));
}

TEST_CASE("Overwriting goes on after a restart")
{
    const HistoryFile file;
    prepare(file, entriesOfDays({1}));
    const QString old = file.path() + ".erasing-1";
    {
        QFile left(old);
        REQUIRE(left.open(QIODevice::WriteOnly));
        REQUIRE(left.write(QByteArray(20'000'000, 'x')) > 0);
    }
    const QTemporaryDir folder;
    HistoryService service(file.path());
    Recording recording(service, [] { return false; }, noRecorder());
    Settings settings(folder.path() + "/clip.conf");
    Retention retention(service, &recording, settings);
    service.open(&service, {});
    CHECK(eventually([&] { return !QFileInfo::exists(old) && !retention.isOverwriting(); }));
}

TEST_CASE("Everything is deleted again during the overwriting")
{
    const HistoryFile file;
    prepare(file, entriesOfDays({1}));
    {
        QFile left(file.path() + ".erasing-1");
        REQUIRE(left.open(QIODevice::WriteOnly));
        REQUIRE(left.resize(400'000'000));
    }
    const QTemporaryDir folder;
    HistoryService service(file.path());
    Recording recording(service, [] { return false; }, noRecorder());
    Settings settings(folder.path() + "/clip.conf");
    Retention retention(service, &recording, settings); // its next look at the old files is 10 minutes away
    service.open(&service, {});
    REQUIRE(eventually([&] { return retention.isOverwriting(); }));
    retention.deleteAll();
    REQUIRE(eventually([&] { return !retention.isDeletingAll(); }));
    REQUIRE(retention.isOverwriting()); // still the first one
    CHECK(eventually([&] { return HistoryStore::replacedFiles(file.path()).isEmpty() && !retention.isOverwriting(); }, 60'000));
    CHECK_FALSE(retention.overwritingTrouble());
}

TEST_CASE("Old file cannot be overwritten")
{
    Retained test(entriesOfDays({1}));
    const QString old = test.file.path() + ".erasing-1", other = test.folder.path() + "/other";
    {
        QFile file(other);
        REQUIRE(file.open(QIODevice::WriteOnly));
        REQUIRE(file.write("somebody's") > 0);
    }
    REQUIRE(QFile::link(other, old)); // not followed, so it cannot be done
    REQUIRE(eventually([&] { return test.retention->overwritingTrouble().has_value(); }));
    QTest::qWait(300);
    CHECK(test.retention->overwritingTrouble());
    CHECK(bytesOf(other) == "somebody's");
    CHECK(test.titles().size() == 1);

    REQUIRE(QFile::remove(old));
    CHECK(eventually([&] { return !test.retention->overwritingTrouble(); }));
}

TEST_CASE("Check in the middle of a deletion that is taken back")
{
    Retained test(entriesOfDays({3, 2, 1}));
    StoreAccess::onReplacementStep([](ReplacementStep step) {
        if (step != ReplacementStep::KeptMoved)
            return;
        QThread::msleep(400); // several checks see the history under the name of an old file
        throw StoreError::Failed;
    });
    const auto restore = qScopeGuard([] { StoreAccess::onReplacementStep({}); });
    test.retention->deleteAll();
    REQUIRE(eventually([&] { return !test.retention->isDeletingAll(); }));
    CHECK(test.retention->deletingTrouble() == StoreError::Failed);
    CHECK(test.titles() == QStringList{"1 days", "2 days", "3 days"});
}

TEST_CASE("History behind a link is deleted where it is")
{
    const HistoryFile file;
    prepare(file, entriesOfDays({1}));
    const QTemporaryDir folder;
    const QString link = folder.path() + "/history.db";
    REQUIRE(QFile::link(file.path(), link));
    HistoryService service(link);
    Recording recording(service, [] { return false; }, noRecorder());
    Settings settings(folder.path() + "/clip.conf");
    Retention retention(service, &recording, settings);
    service.open(&service, {});
    REQUIRE(eventually([&] { return retention.overview().has_value(); }));
    CHECK(QFileInfo(service.path()).canonicalFilePath() == QFileInfo(file.path()).canonicalFilePath());
    retention.deleteAll();
    REQUIRE(eventually([&] { return !retention.isDeletingAll() && !retention.isOverwriting(); }));
    CHECK_FALSE(retention.deletingTrouble());
    CHECK(eventually([&] { return !file.allBytes().contains("1 days"); }));
    CHECK(QFileInfo(link).isSymLink());
}

TEST_CASE("Copies that arrive after the clearing of their time")
{
    RecordingWindow test;
    test.open();
    test.connectRecorder();
    const QTemporaryDir folder;
    Settings settings(folder.path() + "/clip.conf");
    Retention retention(*test.service, test.recording.get(), settings);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    HistoryStore::Range lastHour;
    lastHour.fromMs = now - 60 * minute;

    SECTION("late")
    {
        lastHour.toMs = now;
        retention.clear(lastHour);
        test.copy(textCopy("before", now - 1'000));
        test.copy(textCopy("long ago", now - 90 * minute));
        test.copy(textCopy("after", now + 60'000));
        REQUIRE(eventually([&] { return test.titles().size() == 2; }));
        CHECK(test.titles() == QStringList{"after", "long ago"});
    }
    SECTION("while the history is asked whether it is new")
    {
        Occupied busy(*test.service);
        test.recorder->send(handover::Copy{1, true, textCopy("before", now - 1'000)});
        REQUIRE(eventually([&] { return test.recording->waitingCopies() == 1; }));
        retention.clear(lastHour);
        busy.release();
        REQUIRE(eventually([&] { return test.recording->waitingCopies() == 0; }));
        QTest::qWait(300);
        CHECK(test.titles().isEmpty());
    }
    SECTION("only pictures")
    {
        lastHour.picturesOnly = true;
        Occupied busy(*test.service);
        test.copy(textCopy("text", now - 1'000));
        test.copy(pictureCopy("pixels", QSize(3, 2), "image/png", now - 1'000));
        NewEntry fromBrowser = pictureCopy("more pixels", QSize(4, 2), "image/png", now - 1'000);
        fromBrowser.formats.prepend(Format{"text/html", "<img src='x'>"}); // for the history a picture like the other
        test.copy(fromBrowser);
        REQUIRE(eventually([&] { return test.recording->waitingCopies() == 3; }));
        retention.clear(lastHour);
        CHECK(test.recording->waitingCopies() == 1);
        busy.release();
        CHECK(eventually([&] { return test.titles() == QStringList{"text"}; }));
    }
    CHECK(test.recording->report() == Recording::Report());
}

TEST_CASE("Copies of a program are cleared while they wait")
{
    RecordingWindow test;
    test.open();
    test.connectRecorder();
    const auto copyOf = [](const QString& text, std::optional<Program> program) {
        NewEntry entry = textCopy(text, QDateTime::currentMSecsSinceEpoch());
        entry.program = std::move(program);
        return entry;
    };
    const auto note = qEnvironmentVariable("XDG_RUNTIME_DIR") + "/clip/kept-out";
    HistoryStore::Range range;
    range.programIds = {"org.example.one"};
    const Program one{"Org.Example.One", "One"}, two{"org.example.two", "Two"};
    const bool isLast = GENERATE(true, false); // what is on the clipboard now is of this program
    {
        Occupied busy(*test.service);
        test.copy(copyOf("of another", two));
        test.copy(copyOf("of nobody", {}));
        test.copy(copyOf("secret", one));
        if (!isLast)
            test.copy(copyOf("of another again", two));
        REQUIRE(eventually([&] { return test.recording->waitingCopies() == (isLast ? 3 : 4); }));
        test.recording->forget(range, QDateTime::currentMSecsSinceEpoch() + 1);
        CHECK(test.recording->waitingCopies() == (isLast ? 2 : 3));
        CHECK(QFile::exists(note) == isLast);
        busy.release();
    }
    NewEntry late = copyOf("late secret", one);
    late.copiedAtMs -= 1'000;
    test.copy(late);
    test.copy(copyOf("last", {}));
    CHECK(eventually([&] { return test.titles().value(0) == "last"; }));
    CHECK_FALSE((test.titles().contains("secret") || test.titles().contains("late secret")));
    CHECK(test.titles().size() == (isLast ? 3 : 4));
    CHECK(test.recording->report() == Recording::Report());
}

TEST_CASE("Note about content that was kept out")
{
    using handover::Reading, handover::ReadingDone, handover::ReadingResult, handover::Stage;
    RecordingWindow test;
    test.open();
    test.connectRecorder();
    const auto note = qEnvironmentVariable("XDG_RUNTIME_DIR") + "/clip/kept-out";
    const auto isNoted = [&] { return eventually([&] { return QFile::exists(note); }, 1'000); };
    const auto isGone = [&] { return eventually([&] { return !QFile::exists(note); }, 1'000); };
    const auto isStillNoted = [&] { QTest::qWait(200); return QFile::exists(note); };
    test.recorder->send(Reading{"names", Stage::Mark, false});
    test.recorder->send(ReadingDone{ReadingResult::KeptOut});
    REQUIRE(isNoted());

    SECTION("until the next content has been read")
    {
        test.recorder->send(Reading{"other names", Stage::Mark, false});
        test.recorder->send(Reading{"other names", Stage::Content, false});
        CHECK(isStillNoted());
        test.recorder->send(ReadingDone{GENERATE(ReadingResult::Taken, ReadingResult::Nothing, ReadingResult::Failed, ReadingResult::NotACopy)});
        CHECK(isGone());
    }
    SECTION("the next copy was cleared")
    {
        test.recording->forget({}, QDateTime::currentMSecsSinceEpoch() + 60'000);
        test.recorder->send(Reading{"other names", Stage::Mark, false});
        test.recorder->send(Reading{"other names", Stage::Content, false});
        test.copy("cleared");
        test.recorder->send(ReadingDone{ReadingResult::Taken});
        CHECK(isStillNoted());
        CHECK(test.titles().isEmpty());
        test.recorder->send(Reading{"names", Stage::Mark, false});
        test.recorder->send(ReadingDone{ReadingResult::Nothing});
        CHECK(isGone());
    }
    SECTION("Clip's own copy is none, and the recorder goes before the program is known")
    {
        test.recorder->send(Reading{"own", Stage::Mark, false});
        test.recorder->send(ReadingDone{ReadingResult::NotACopy});
        REQUIRE(isGone());
        test.recorder->send(Reading{"names", Stage::Mark, false});
        QTest::qWait(100);
        test.recorder.reset();
        CHECK(isNoted());
    }
}

TEST_CASE("Copy that could not be saved is cleared")
{
    RecordingWindow test;
    test.open();
    test.connectRecorder();
    const QTemporaryDir folder;
    Settings settings(folder.path() + "/clip.conf");
    Retention retention(*test.service, test.recording.get(), settings);
    test.service->failNext(StoreError::DiskFull);
    test.copy("secret");
    REQUIRE(eventually([&] { return test.recording->trouble() == StoreError::DiskFull; }));
    {
        Occupied busy(*test.service);
        test.service->failNext(StoreError::DiskFull);
        QTest::qWait(300); // it is tried again meanwhile
        retention.clear({});
        busy.release();
    }
    CHECK(eventually([&] { return test.recording->waitingCopies() == 0 && !test.recording->trouble(); }));
    CHECK(test.titles().isEmpty());
}

TEST_CASE("Copy while a damaged history is deleted")
{
    RecordingWindow test;
    test.open();
    test.connectRecorder();
    const QTemporaryDir folder;
    Settings settings(folder.path() + "/clip.conf");
    Retention retention(*test.service, test.recording.get(), settings);
    test.service->failNext(StoreError::Damaged);
    test.copy("before");
    REQUIRE(eventually([&] { return test.recording->trouble() == StoreError::Damaged; }));
    {
        Occupied busy(*test.service);
        retention.deleteAll();
        test.window->hide(); // from now on a damaged history would be replaced at once
        test.copy("afterwards");
        QTest::qWait(200);
        busy.release();
    }
    CHECK(eventually([&] { return !retention.isDeletingAll() && test.recording->waitingCopies() == 0; }));
    CHECK(eventually([&] { return !retention.isOverwriting(); }));
    CHECK(test.file.names().filter("damaged").isEmpty()); // the new one was not put aside
    test.window->showFresh();
    CHECK(eventually([&] { return test.titles() == QStringList{"afterwards"}; }));
}

namespace {

constexpr qint64 gigabyte = 1'000'000'000;

// The window with the checks; the size of the history is handed in.
class LargeTest : public RecordingWindow {
public:
    explicit LargeTest(const QString& settingsPath, qint64 size) : bytes(size)
    {
        beforeOpening = [this, settingsPath, before = beforeOpening](HistoryService& service) {
            before(service);
            values = std::make_unique<Settings>(settingsPath);
            Retention::Times times;
            times.bytes = [this] { return bytes; };
            times.everyMs = 40;
            retention = std::make_unique<Retention>(service, recording.get(), *values, times);
            window->attach(*retention);
        };
    }
    ~LargeTest() { retention.reset(); }
    bool isTold() const { return child("historyLarge")->isVisible(); }

    qint64 bytes;
    std::unique_ptr<Settings> values;
    std::unique_ptr<Retention> retention;
};

} // namespace

TEST_CASE("Large history is mentioned once")
{
    const QTemporaryDir folder;
    const QString path = folder.path() + "/clip.conf";
    {
        LargeTest test(path, gigabyte - 1);
        test.open();
        QTest::qWait(200);
        CHECK_FALSE(test.isTold());
        test.bytes = gigabyte;
        CHECK(eventually([&] { return test.isTold(); }));
        CHECK(test.label("historyLarge") == u"История занимает 1 ГБ. Можно ограничить её размер или срок хранения.");
        QSignalSpy wanted(test.window.get(), &MainWindow::settingsWanted);
        test.click("historyLargeButton");
        REQUIRE(wanted.size() == 1);
        CHECK(wanted.first().first().value<SettingsPage>() == SettingsPage::History);
        test.click("historyLargeDismiss");
        QTest::qWait(200);
        CHECK_FALSE(test.isTold());
    }
    {
        LargeTest test(path, 2 * gigabyte - 1);
        test.open();
        QTest::qWait(200);
        CHECK_FALSE(test.isTold());
        // Said while nobody can see it, it does not count as said.
        test.window->hide();
        test.bytes = 2 * gigabyte;
        QTest::qWait(200);
        CHECK(test.values->sizeTold() == gigabyte);
        test.window->showFresh();
        CHECK(eventually([&] { return test.isTold(); }));
        CHECK(test.values->sizeTold() == 2 * gigabyte);
    }
}

TEST_CASE("No mention with a size limit")
{
    const QTemporaryDir folder;
    LargeTest test(folder.path() + "/clip.conf", 3 * gigabyte);
    Settings(folder.path() + "/clip.conf").setKeepRules({.bytes = 5 * gigabyte});
    test.open();
    QTest::qWait(300);
    CHECK_FALSE(test.isTold());
}
