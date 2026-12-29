#include "history_fixture.hpp"
#include "made_up_copies.hpp"
#include "measuring.hpp"

#include <QElapsedTimer>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <stop_token>
#include <thread>

using namespace clip;
using namespace clip::test;

namespace {

constexpr int entryCount = 100'000;

// A value of /proc/self/status; the peak is counted anew after `resetPeak`.
qint64 memoryMb(const QByteArray& key, bool resetPeak = false)
{
    if (resetPeak) {
        QFile peak("/proc/self/clear_refs");
        REQUIRE(peak.open(QIODevice::WriteOnly));
        REQUIRE(peak.write("5") == 1);
    }
    QFile status("/proc/self/status");
    REQUIRE(status.open(QIODevice::ReadOnly));
    for (const QByteArray& line : status.readAll().split('\n')) {
        if (line.startsWith(key))
            return line.simplified().split(' ').value(1).toLongLong() / 1'000;
    }
    return 0;
}

void noteCpuLimit(Report& report)
{
    QFile cpuLimit("/sys/fs/cgroup/cpu.max");
    if (cpuLimit.open(QIODevice::ReadOnly))
        report.line("cpu.max " + QString::fromLatin1(cpuLimit.readAll().trimmed()));
}

} // namespace

TEST_CASE("performance with 100000 entries")
{
    Report report("performance.txt");
    noteCpuLimit(report);

    // In the build folder, because /tmp may be in memory.
    const HistoryFile file(QStringLiteral("performance-XXXXXX"));
    Copies copies;
    auto store = file.open();
    QElapsedTimer filling;
    filling.start();
    StoreAccess::database(*store).exec("PRAGMA synchronous = OFF");
    REQUIRE(store->add(textCopy("единственный zqxwvj ¤¶")));
    for (int i = 1; i < entryCount; ++i) {
        if (!store->add(copies.next()))
            FAIL("copy " << i << " was not saved");
    }
    REQUIRE(StoreAccess::database(*store).number("SELECT count(*) FROM entry") > entryCount * 99 / 100);
    store.reset();
    qint64 size = 0;
    for (const QString& name : file.names())
        size += QFileInfo(file.folder() + '/' + name).size();
    store = file.open();
    report.line(QStringLiteral("filled in %1 s, %2 MB, %3 MB of searchable text")
                    .arg(filling.elapsed() / 1'000)
                    .arg(size / 1'000'000)
                    .arg(StoreAccess::database(*store).number("SELECT sum(octet_length(folded)) FROM entry_text") / 1'000'000));

    const auto check = [&](const QString& what, double limitMs, const std::function<void()>& action) {
        const double median = medianMs(action);
        report.line(QStringLiteral("%1: %2 ms, limit %3 ms").arg(what).arg(median, 0, 'f', 1).arg(limitMs));
        INFO(what.toStdString());
        CHECK(median <= limitMs);
    };

    report.line("Saving and opening stay fast");
    check("open", 500, [&] {
        store.reset();
        store = file.open();
    });
    QStringList ordinary;
    for (int i = 0; i < 6; ++i)
        ordinary << copies.text(2'000);
    check("save 2000 characters", 50, [&] { REQUIRE(store->add(textCopy(ordinary.takeFirst()))); });

    report.line("Searching stays fast");
    const auto search = [&](const QString& kind, const QString& words, double limitMs) {
        Query query;
        query.words = words;
        const qint64 matches = valueOf(store->count(query));
        check(QStringLiteral("%1 \"%2\", %3 matches").arg(kind, words).arg(matches), limitMs,
              [&] { REQUIRE(store->page(query, 100)); });
        return matches;
    };
    search("no words", "", 50);
    const QString frequent = copies.words().constFirst();
    search("frequent three letters", frequent.left(3), 200);
    search("frequent word", frequent, 200);
    search("two frequent words", frequent + ' ' + copies.words().at(1), 200);
    CHECK(search("rare word", "zqxwvj", 200) == 1);
    CHECK(search("absent word", "щщщщ", 200) == 0);
    search("frequent two letters", "ра", 1'000);
    search("frequent letter", "а", 1'000);
    CHECK(search("rare two letters", "¤¶", 1'000) == 1);
    CHECK(search("absent two letters", "щщ", 1'000) == 0);
    CHECK(search("long and short word", "zqxwvj ¤¶", 1'000) == 1);

    const auto filtered = [&](const QString& name, const std::function<void(Query&)>& set) {
        Query query;
        set(query);
        const qint64 matches = valueOf(store->count(query));
        check(QStringLiteral("filter %1, %2 matches").arg(name).arg(matches), 50, [&] { REQUIRE(store->page(query, 100)); });
    };
    filtered("pinned", [](Query& query) { query.pinnedOnly = true; });
    filtered("pictures", [](Query& query) { query.types = {EntryType::Image}; });
    filtered("links", [](Query& query) { query.types = {EntryType::Link}; });
    filtered("program", [](Query& query) { query.programId = "program7"; });
    filtered("oldest hour", [](Query& query) { query.fromMs = 1; query.toMs = 1'700'000'000'000 + 3'600'000; });

    // Not limited by the specification, but later changes need to know it.
    const auto note = [&](const QString& what, const std::function<void()>& action) {
        report.line(QStringLiteral("for information, %1: %2 ms").arg(what).arg(medianMs(action), 0, 'f', 1));
    };
    const auto counted = [&](const QString& words) {
        return [&, words] {
            Query query;
            query.words = words;
            REQUIRE(store->count(query));
        };
    };
    note("count without words", counted(""));
    note("count of frequent three letters", counted(frequent.left(3)));
    note("count of two letters", counted("ра"));
    note("list of programs", [&] { REQUIRE(store->programs()); });
    note("entries by program", [&] { REQUIRE(store->programCounts()); });
    note("delete and erase one entry", [&] {
        REQUIRE(store->erase(valueOf(store->remove({valueOf(store->page({}, 1)).first().id}))));
    });

    const auto once = [&](const QString& what, const std::function<void()>& action) {
        QElapsedTimer clock;
        clock.start();
        action();
        report.line(QStringLiteral("for information, %1: %2 ms").arg(what).arg(clock.elapsed()));
    };

    report.line("Rewrite stops quickly");
    const qint64 entries = valueOf(store->count({}));
    const auto makeDue = [&] { StoreAccess::database(*store).exec("UPDATE upkeep SET rewrite_due = 1"); };
    makeDue();
    const qint64 memoryBefore = memoryMb("VmRSS", true);
    QElapsedTimer whole;
    whole.start();
    REQUIRE(store->rewrite());
    const qint64 wholeMs = whole.elapsed();
    const qint64 memory = memoryMb("VmHWM") - memoryBefore;
    report.line(QStringLiteral("whole rewrite: %1 ms, %2 MB more memory, limit 100 MB").arg(wholeMs).arg(memory));
    CHECK(memory < 100);
    const auto askToStop = [&](int moments, qint64 durationMs, const std::function<void()>& prepare) {
        double longest = 0;
        int stopped = 0;
        for (int moment = 0; moment < moments; ++moment) {
            prepare();
            std::stop_source stop;
            std::atomic<qint64> askedNs{0};
            QElapsedTimer clock;
            clock.start();
            std::jthread window([&] {
                std::this_thread::sleep_for(std::chrono::milliseconds(durationMs * moment / (moments - 1)));
                askedNs = clock.nsecsElapsed();
                stop.request_stop();
            });
            const bool finished = store->rewrite(stop.get_token()).ok();
            const qint64 endNs = clock.nsecsElapsed();
            window.join();
            stopped += finished ? 0 : 1;
            longest = std::max(longest, static_cast<double>(endNs - askedNs) / 1e6);
        }
        report.line(QStringLiteral("asked to stop at %1 moments: %2 times stopped, longest wait %3 ms, limit 500 ms")
                        .arg(moments).arg(stopped).arg(longest, 0, 'f', 1));
        CHECK(stopped > 0);
        CHECK(longest <= 500);
    };
    askToStop(16, wholeMs, makeDue);
    const auto damageIndex = [&] {
        makeDue();
        StoreAccess::database(*store).exec(
            "UPDATE entry_search_data SET block = zeroblob(length(block)) WHERE id = (SELECT id FROM entry_search_data"
            " WHERE id > 10 ORDER BY id LIMIT 1 OFFSET (SELECT count(*) / 2 FROM entry_search_data))");
    };
    damageIndex();
    whole.start();
    REQUIRE(store->rewrite());
    const qint64 repairMs = whole.elapsed();
    report.line(QStringLiteral("rewrite that repairs a damaged search index: %1 ms").arg(repairMs));
    askToStop(5, repairMs, damageIndex);
    CHECK(valueOf(store->count({})) == entries);

    QList<qint64> many;
    for (const EntrySummary& entry : valueOf(store->page({}, 2'000)))
        many << entry.id;
    REQUIRE(store->remove(many));
    report.line(QStringLiteral("searchable text of the 2000 newest entries: %1 KB")
                    .arg(StoreAccess::database(*store).number("SELECT sum(octet_length(folded)) FROM entry_text"
                                                              " WHERE entry_id IN (SELECT id FROM entry WHERE deletion IS NOT NULL)") / 1'000));
    REQUIRE(store->restore(StoreAccess::database(*store).number("SELECT max(deletion) FROM entry")));
    once("erase 2000 entries", [&] { REQUIRE(store->erase(valueOf(store->remove(many)))); });
    for (const EntrySummary& entry : valueOf(store->page({}, entryCount * 2)))
        many << entry.id;
    once("erase everything", [&] { REQUIRE(store->erase(valueOf(store->remove(many)))); });
    CHECK(valueOf(store->count({})) == 0);
}

TEST_CASE("Erasing stops quickly with 100000 entries")
{
    Report report("erasing.txt");
    noteCpuLimit(report);
    const HistoryFile file(QStringLiteral("performance-XXXXXX"));
    Copies copies;
    const auto store = file.open();
    StoreAccess::database(*store).exec("PRAGMA synchronous = OFF");
    for (int i = 0; i < entryCount; ++i) {
        if (!store->add(copies.next()))
            FAIL("copy " << i << " was not saved");
    }
    StoreAccess::database(*store).exec("PRAGMA synchronous = FULL");

    QElapsedTimer clock;
    const auto ms = [&] { return static_cast<double>(clock.nsecsElapsed()) / 1e6; };
    const auto line = [&](const QString& what, double value) { report.line(QStringLiteral("%1: %2 ms").arg(what).arg(value, 0, 'f', 0)); };

    clock.start();
    const QList<HistoryStore::EntryAt> chosen = valueOf(store->outdated({.entries = entryCount / 10}, 1));
    line(QStringLiteral("choose %1 entries by number").arg(chosen.size()), ms());
    clock.start();
    REQUIRE(store->outdated({.bytes = 1'000'000}, 1));
    line("choose by size", ms());
    double longest = 0;
    for (qsizetype start = 0; start < chosen.size(); start += 5'000) {
        clock.start();
        REQUIRE(store->hide(chosen.mid(start, 5'000), HistoryStore::Reason::Limit));
        longest = std::max(longest, ms());
    }
    line("hide 5000, longest", longest);
    CHECK(longest <= 500);
    clock.start();
    const HistoryStore::Waiting waiting = valueOf(store->waiting());
    CHECK(waiting.isMuch);
    line(QStringLiteral("count %1 waiting").arg(waiting.entries), ms());
    clock.start();
    REQUIRE(store->waiting());
    line("count them again", ms());

    // When each part of a run begins, and how long the run takes.
    using Run = std::function<bool(std::stop_token)>; // whether it came to its end
    const auto timesOf = [&](const Run& run) {
        std::map<EraseStep, double> times;
        clock.start();
        StoreAccess::onEraseStep(*store, [&](EraseStep step) { times[step] = ms(); });
        REQUIRE(run({}));
        StoreAccess::onEraseStep(*store, {});
        return std::pair(times, ms());
    };
    // Asks to stop at moments spread over a part of the run; the copy that is behind it is saved right afterwards.
    int number = 0;
    const auto askToStop = [&](const QString& what, const Run& run, EraseStep from, double durationMs, int moments) {
        double longest = 0, longestWithCopy = 0;
        int stopped = 0;
        for (int moment = 0; moment < moments; ++moment) {
            std::stop_source stop;
            std::atomic<double> asked{-1};
            std::jthread window;
            clock.start();
            StoreAccess::onEraseStep(*store, [&](EraseStep step) {
                if (step == from && !window.joinable()) {
                    window = std::jthread([&, moment] {
                        std::this_thread::sleep_for(std::chrono::microseconds(static_cast<qint64>(durationMs * 1'000 * moment / moments)));
                        asked = ms();
                        stop.request_stop();
                    });
                }
            });
            stopped += run(stop.get_token()) ? 0 : 1;
            const double end = ms();
            StoreAccess::onEraseStep(*store, {});
            REQUIRE(window.joinable());
            window.join();
            longest = std::max(longest, end - asked);
            REQUIRE(store->add(textCopy(QStringLiteral("copy %1").arg(++number))));
            if (end > asked)
                longestWithCopy = std::max(longestWithCopy, ms() - asked);
        }
        report.line(QStringLiteral("%1, asked to stop at %2 moments in %3 ms: %4 times stopped, longest wait %5 ms, limit 500 ms;"
                                   " with the copy %6 ms, limit 1000 ms")
                        .arg(what).arg(moments).arg(durationMs, 0, 'f', 0).arg(stopped)
                        .arg(longest, 0, 'f', 0).arg(longestWithCopy, 0, 'f', 0));
        CHECK(longest <= 500);
        CHECK(longestWithCopy <= 1'000);
    };

    for (const int entries : {1, 10, 50, 200, 1'000}) {
        const Run piece = [&](std::stop_token stop) { return store->eraseSome(entries, stop).ok(); };
        const auto [times, whole] = timesOf(piece);
        report.line(QStringLiteral("piece of %1: %2 ms, of them commit %3 ms, free pages %4 ms, log %5 ms, counting %6 ms")
                        .arg(entries).arg(whole, 0, 'f', 0)
                        .arg(times.at(EraseStep::Committed) - times.at(EraseStep::BeforeCommit), 0, 'f', 0)
                        .arg(times.at(EraseStep::Vacuumed) - times.at(EraseStep::Committed), 0, 'f', 0)
                        .arg(times.at(EraseStep::WrittenBack) - times.at(EraseStep::Vacuumed), 0, 'f', 0)
                        .arg(whole - times.at(EraseStep::WrittenBack), 0, 'f', 0));
        if (entries != 200)
            continue;
        askToStop("piece of 200", piece, EraseStep::Begun, whole, 16);
        askToStop("its commit", piece, EraseStep::BeforeCommit, times.at(EraseStep::Committed) - times.at(EraseStep::BeforeCommit), 8);
        askToStop("its writing back", piece, EraseStep::Committed, whole - times.at(EraseStep::Committed), 8);
    }

    const Run anew = [&](std::stop_token stop) { return store->eraseTexts(stop).ok(); };
    // A stopped run changes nothing, so the texts still wait at the next moment until a run comes to its end.
    askToStop("emptying the index", anew, EraseStep::TextsDeleted, 400, 8);
    askToStop("indexing anew with the texts to erase", anew, EraseStep::Begun, 2'400, 24);
    const auto [times, whole] = timesOf(anew);
    askToStop("indexing anew", anew, EraseStep::Begun, whole, 16);
    const double commit = times.at(EraseStep::Committed) - times.at(EraseStep::BeforeCommit);
    report.line(QStringLiteral("indexing anew: %1 ms, of them commit %2 ms, log %3 MB").arg(whole, 0, 'f', 0).arg(commit, 0, 'f', 0)
                    .arg(QFileInfo(file.path() + "-wal").size() / 1'000'000));
    askToStop("its commit", anew, EraseStep::BeforeCommit, commit, 8);
    const Run cleanUp = [&](std::stop_token stop) { return store->eraseSome(1, stop).ok(); };
    askToStop("writing back its log", cleanUp, EraseStep::Committed, 1'500, 8);
    const auto [last, writingBack] = timesOf(cleanUp);
    report.line(QStringLiteral("a piece after it: %1 ms, of them free pages %2 ms, log %3 ms").arg(writingBack, 0, 'f', 0)
                    .arg(last.at(EraseStep::Vacuumed) - last.at(EraseStep::Committed), 0, 'f', 0)
                    .arg(last.at(EraseStep::WrittenBack) - last.at(EraseStep::Vacuumed), 0, 'f', 0));
    const Run entriesOnly = [&](std::stop_token stop) { return store->eraseSome(1'000, stop).ok(); };
    line("a piece of 1000 without texts", timesOf(entriesOnly).second);
}
