#include "made_up_copies.hpp"
#include "measuring.hpp"
#include "window_fixture.hpp"

#include <QFile>
#include <QScrollBar>

#include <sched.h>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

constexpr int entryCount = 100'000;

struct Extreme {
    QString name;
    NewEntry copy;
};

// Each as large as the preview allows.
QList<Extreme> extremes()
{
    const auto html = [](const QString& name, const QByteArray& html) { return Extreme{name, formattedCopy(name, html)}; };
    QByteArray cells = "<table border=1>";
    for (int row = 0; row < 100; ++row)
        cells += "<tr>" + QByteArray("<td>some words in a cell</td>").repeated(10) + "</tr>";
    return {
        {"100000 characters", textCopy("100000 characters" + QString(" and words").repeated(9'998))},
        {"long pieces", textCopy("long pieces" + (' ' + QString(5'000, u'x')).repeated(4))},
        html("300 KB of words", QByteArray("<p>words</p>") + QByteArray("words and more ").repeated(6'600) + "<!--" + QByteArray(200'000, 'x') + "-->"),
        html("20000 tags", QByteArray("<b>ab</b> ").repeated(9'999)),
        html("1000 cells", cells + "</table>"),
        html("2000 list items", "<ul>" + QByteArray("<li>some words</li>").repeated(1'995) + "</ul>"),
        html("1000 pictures", QByteArray("<img src=a.png> word ").repeated(1'000)),
        html("8 tables deep", QByteArray("<table><tr><td>").repeated(8) + "x" + QByteArray("</td></tr></table>").repeated(8)),
    };
}

} // namespace

TEST_CASE("window performance with 100000 entries")
{
    Report report("window-performance.txt");
    QFile cpuLimit("/sys/fs/cgroup/cpu.max");
    if (cpuLimit.open(QIODevice::ReadOnly))
        report.line("cpu.max " + QString::fromLatin1(cpuLimit.readAll().trimmed()));

    // The limits hold for 2 processors; the container may have more. The store's thread, made later, inherits this.
    cpu_set_t all, two;
    REQUIRE(::sched_getaffinity(0, sizeof all, &all) == 0);
    CPU_ZERO(&two);
    for (int cpu = 0; cpu < CPU_SETSIZE && CPU_COUNT(&two) < 2; ++cpu) {
        if (CPU_ISSET(cpu, &all))
            CPU_SET(cpu, &two);
    }
    REQUIRE(::sched_setaffinity(0, sizeof two, &two) == 0);
    report.line(QStringLiteral("limited to %1 processors").arg(CPU_COUNT(&two)));

    WindowTest test;
    test.file = HistoryFile(QStringLiteral("performance-XXXXXX")); // in the build folder, because /tmp may be in memory
    Copies copies;
    QElapsedTimer clock;
    clock.start();
    prepare(test.file, [&](HistoryStore& store) {
        StoreAccess::database(store).exec("PRAGMA synchronous = OFF");
        REQUIRE(store.add(textCopy("единственный zqxwvj")));
        for (int i = 1; i < entryCount; ++i) {
            if (!store.add(copies.next()))
                FAIL("copy " << i << " was not saved");
        }
    });
    report.line(QStringLiteral("filled in %1 s").arg(clock.elapsed() / 1'000));

    const auto check = [&](const QString& what, double ms, double limitMs) {
        report.line(QStringLiteral("%1: %2 ms, limit %3 ms").arg(what).arg(ms, 0, 'f', 0).arg(limitMs));
        INFO(what.toStdString());
        CHECK(ms <= limitMs);
    };
    // Waits as finely as the measurement needs.
    const auto shown = [&] {
        while (!test.window->isUpToDate())
            QCoreApplication::processEvents(QEventLoop::AllEvents | QEventLoop::WaitForMoreEvents, 5);
        test.view()->viewport()->repaint();
    };
    // Nothing of the search before must still run.
    const auto quiet = [&] {
        REQUIRE(eventually([&] { return test.window->isPreviewUpToDate() && !test.label("count").isEmpty(); }, 20'000));
        QTest::qWait(50);
    };

    check("start until the first entries", medianMs([&] {
        test.window.reset();
        test.service.reset();
        test.service = std::make_unique<HistoryService>(test.file.path());
        test.window = std::make_unique<MainWindow>(*test.service, test.scheme, Wording(test.language), test.clock, test.timings, test.outside);
        test.window->openHistory();
        test.window->showFresh();
        shown();
    }), 1'000);
    REQUIRE(QTest::qWaitForWindowActive(test.window.get()));

    PauseMeter pauses;
    const QString frequent = copies.words().constFirst();
    for (const QString& words : {frequent.left(3), frequent, frequent + ' ' + copies.words().at(1), QString("zqxwvj"), QString("щщщщ"),
                                 QString("ра"), QString("а"), QString("щщ")}) {
        QList<double> times;
        qint64 longest = 0;
        for (int run = 0; run < 6; ++run) {
            test.search()->clear();
            shown();
            quiet();
            pauses.restart();
            clock.start();
            test.search()->insert(words);
            shown();
            if (run > 0) // the first one only warms up
                times << static_cast<double>(clock.nsecsElapsed()) / 1e6;
            longest = std::max(longest, pauses.longestMs());
        }
        std::ranges::sort(times);
        check(QStringLiteral("search \"%1\"").arg(words), times[2], words.size() >= 3 ? 700 : 2'500);
        check(QStringLiteral("  longest pause"), static_cast<double>(longest), 100);
    }
    test.search()->clear();
    shown();
    quiet();

    // Scrolling through 10,000 entries: page by page, then by dragging the bar to the end again and again.
    pauses.restart();
    clock.start();
    while (test.list().rowCount() < 10'000) {
        REQUIRE(clock.elapsed() < 120'000);
        QScrollBar* bar = test.view()->verticalScrollBar();
        bar->setValue(bar->value() + (test.list().rowCount() < 1'000 ? bar->pageStep() : bar->maximum()));
        QTest::qWait(5);
    }
    check("scrolling, longest pause", static_cast<double>(pauses.longestMs()), 100);
    report.line(QStringLiteral("for information, 10000 entries in %1 ms").arg(clock.elapsed()));

    test.view()->setCurrentIndex(test.list().index(0));
    quiet();
    qint64 ordinary = 0, large = 0;
    int largeCount = 0;
    for (int step = 0; step < 600; ++step) {
        const bool wasLarge = test.list().at(test.view()->currentIndex().row()).size > 20'000;
        pauses.restart();
        test.press(Qt::Key_Down);
        // Some pass by quickly, others are looked at.
        if (step % 2 == 0)
            REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
        else
            QTest::qWait(10);
        const bool isLarge = test.list().at(test.view()->currentIndex().row()).size > 20'000;
        qint64& longest = wasLarge || isLarge ? large : ordinary;
        longest = std::max(longest, pauses.longestMs());
        largeCount += isLarge ? 1 : 0;
    }
    check("entry by entry, longest pause", static_cast<double>(ordinary), 100);
    check(QStringLiteral("  at %1 large entries").arg(largeCount), static_cast<double>(large), 300);

    for (const Extreme& extreme : extremes()) {
        std::atomic<bool> added = false;
        test.service->occupy([&](HistoryStore* store) { added = store->add(extreme.copy).ok(); });
        REQUIRE(eventually([&] { return added.load(); }));
        test.search()->setText(extreme.name);
        shown();
        quiet();
        QList<double> times;
        for (int run = 0; run < 5; ++run) {
            test.view()->setCurrentIndex({});
            QTest::qWait(80);
            pauses.restart();
            test.view()->setCurrentIndex(test.list().index(0));
            REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
            QTest::qWait(20);
            times << static_cast<double>(pauses.longestMs());
        }
        std::ranges::sort(times);
        check(QStringLiteral("preview of %1, longest pause").arg(extreme.name), times.last(), 300);
    }
}
