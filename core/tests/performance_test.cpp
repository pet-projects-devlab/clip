#include "history_fixture.hpp"

#include <QElapsedTimer>
#include <QRandomGenerator>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <functional>
#include <stop_token>
#include <thread>

using namespace clip;
using namespace clip::test;

namespace {

constexpr int entryCount = 100'000;

// Made-up copies, the same in every run.
class Copies {
public:
    Copies()
    {
        for (int i = 0; i < 20'000; ++i)
            m_words << (i % 3 < 2 ? word(u"бвгдзклмнпрст", u"аеиоу", u"йныхм") : word(u"bcdfgklmnprst", u"aeiou", u"nrst"));
    }

    // Of 100 copies 95 are texts, 3 file lists and 2 pictures.
    NewEntry next()
    {
        const int number = m_number++;
        NewEntry copy;
        copy.copiedAtMs = 1'700'000'000'000 + number * 60'000LL;
        copy.program = Program{QStringLiteral("program%1").arg(number % 20), QStringLiteral("Program %1").arg(number % 20)};
        if (number % 100 < 95) {
            copy.formats = {{"text/plain", text(length()).toUtf8()}};
        } else if (number % 100 < 98) {
            for (int i = 0; i <= number % 5; ++i)
                copy.files << FileDetails{"file:///home/u/" + (randomWord() + u'/' + randomWord()).toUtf8().toPercentEncoding("/")
                                              + ".txt", false, 1'000, 1};
        } else {
            QByteArray picture(50'000, Qt::Uninitialized);
            m_random.generate(picture.begin(), picture.end());
            copy.formats = {{"image/png", picture}};
            copy.imageSize = QSize(640, 480);
        }
        return copy;
    }

    QString text(int characters)
    {
        QString result;
        while (result.size() < characters)
            result += randomWord() + u' ';
        return result.left(characters);
    }

    const QStringList& words() const { return m_words; }

private:
    QString word(QStringView consonants, QStringView vowels, QStringView endings)
    {
        const auto any = [&](QStringView letters) { return letters[m_random.bounded(letters.size())]; };
        QString result;
        for (int syllable = m_random.bounded(1, 5); syllable > 0; --syllable) {
            result += any(consonants);
            result += any(vowels);
        }
        return result + any(endings);
    }

    // Some words are much more frequent than others, as in real texts.
    const QString& randomWord()
    {
        const double x = m_random.generateDouble();
        return m_words[static_cast<qsizetype>(x * x * x * static_cast<double>(m_words.size()))];
    }

    int length()
    {
        const int kind = m_random.bounded(1'000);
        if (kind < 800)
            return m_random.bounded(20, 220);
        if (kind < 970)
            return m_random.bounded(200, 2'200);
        if (kind < 998)
            return m_random.bounded(2'000, 22'000);
        return 100'000;
    }

    QRandomGenerator m_random{20261227};
    QStringList m_words;
    int m_number = 0;
};

// Median of five runs in milliseconds, after one run that does not count.
double medianMs(const std::function<void()>& action)
{
    action();
    QList<double> times;
    for (int run = 0; run < 5; ++run) {
        QElapsedTimer clock;
        clock.start();
        action();
        times << static_cast<double>(clock.nsecsElapsed()) / 1e6;
    }
    std::ranges::sort(times);
    return times[2];
}

// ctest hides the output of a test that passes, so the table also goes into a file.
class Report {
public:
    Report() : m_file(std::fopen("performance.txt", "w")) { REQUIRE(m_file); }
    ~Report() { std::fclose(m_file); }
    void line(const QString& text)
    {
        std::puts(qUtf8Printable(text));
        std::fputs(qUtf8Printable(text + u'\n'), m_file);
        std::fflush(m_file);
    }

private:
    std::FILE* m_file;
};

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

} // namespace

TEST_CASE("performance with 100000 entries")
{
    Report report;
    QFile cpuLimit("/sys/fs/cgroup/cpu.max");
    if (cpuLimit.open(QIODevice::ReadOnly))
        report.line("cpu.max " + QString::fromLatin1(cpuLimit.readAll().trimmed()));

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
