#include "file_fixture.hpp"
#include "made_up_copies.hpp"
#include "measuring.hpp"
#include "picture_view.hpp"
#include "pictures.hpp"
#include "quick_window.hpp"
#include "settings_fixture.hpp"
#include "window_fixture.hpp"

#include <QFile>
#include <QListWidget>
#include <QPainter>
#include <QScopeGuard>
#include <QScrollArea>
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

// The limits hold for 2 processors; the container may have more. The store's thread, made later, inherits this.
void limitProcessors(Report& report)
{
    QFile cpuLimit("/sys/fs/cgroup/cpu.max");
    if (cpuLimit.open(QIODevice::ReadOnly))
        report.line("cpu.max " + QString::fromLatin1(cpuLimit.readAll().trimmed()));

    cpu_set_t all, two;
    REQUIRE(::sched_getaffinity(0, sizeof all, &all) == 0);
    CPU_ZERO(&two);
    for (int cpu = 0; cpu < CPU_SETSIZE && CPU_COUNT(&two) < 2; ++cpu) {
        if (CPU_ISSET(cpu, &all))
            CPU_SET(cpu, &two);
    }
    REQUIRE(::sched_setaffinity(0, sizeof two, &two) == 0);
    report.line(QStringLiteral("limited to %1 processors").arg(CPU_COUNT(&two)));
}

void check(Report& report, const QString& what, double ms, double limitMs)
{
    report.line(QStringLiteral("%1: %2 ms, limit %3 ms").arg(what).arg(ms, 0, 'f', 0).arg(limitMs));
    INFO(what.toStdString());
    CHECK(ms <= limitMs);
}

// Waits as finely as the measurement needs.
template <class Condition>
void waitFor(Condition condition, int ms = 20'000)
{
    QElapsedTimer clock;
    clock.start();
    while (!condition()) {
        REQUIRE(clock.elapsed() < ms);
        QCoreApplication::processEvents(QEventLoop::AllEvents | QEventLoop::WaitForMoreEvents, 5);
    }
}

// Pictures of 1920 x 1080 as people copy them: windows, a photograph, and rarely one that compresses badly.
QList<QPair<QByteArray, QByteArray>> largePictures()
{
    QRandomGenerator random(1);
    const QSize size(1920, 1080);
    QList<QPair<QByteArray, QByteArray>> all;
    for (int i = 0; i < 6; ++i) {
        QImage image = filled(size, QColor::fromHsv(i * 50, 20, 250));
        QPainter painter(&image);
        for (int line = 0; line < 25; ++line) {
            QFont font;
            font.setPixelSize(12 + random.bounded(8));
            painter.setFont(font);
            QString text;
            for (int letter = 0; letter < 200; ++letter)
                text += QChar(u'а' + random.bounded(32));
            painter.setPen(QColor::fromHsv(random.bounded(360), 200, 120));
            painter.drawText(random.bounded(400), 40 * line + 24, text);
        }
        painter.end();
        all << qMakePair("image/png", encoded(image, "png"));
    }
    QImage photo(480, 270, QImage::Format_RGB32);
    for (int y = 0; y < photo.height(); ++y) {
        for (int x = 0; x < photo.width(); ++x)
            photo.setPixel(x, y, qRgb(random.bounded(80) + x / 4, random.bounded(80) + y / 2, 120 + random.bounded(60)));
    }
    photo = photo.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    all << qMakePair("image/jpeg", encoded(photo, "jpg")) << qMakePair("image/png", encoded(photo, "png"));
    return all;
}

// The small window beside the main one, as in the program. The main one stays hidden.
class QuickMeasurement : public WindowTest {
public:
    explicit QuickMeasurement(Report& report) : m_report(report) { file = HistoryFile(QStringLiteral("performance-XXXXXX")); }
    void begin()
    {
        service = std::make_unique<HistoryService>(file.path());
        window = std::make_unique<MainWindow>(*service, scheme, Wording(language), clock, timings, outside);
        quick = std::make_unique<QuickWindow>(*service, scheme, Wording(language), clock, window->pictures(), window->files(), window->icons(), 100,
                                              QuickWindow::Timings());
        window->openHistory();
        REQUIRE(eventually([&] { return service->lastOpening().has_value(); }, 20'000));
    }
    EntryView* rows() const { return quick->findChild<EntryView*>("quickList"); }
    QLineEdit* field() const { return quick->findChild<QLineEdit*>("quickSearch"); }
    void shown() const
    {
        waitFor([&] { return quick->isUpToDate(); });
        rows()->viewport()->repaint();
        REQUIRE(rows()->rowsInView().size() == 12);
    }
    bool isComplete() const
    {
        const auto& entries = *static_cast<const EntryList*>(rows()->model());
        return std::ranges::all_of(rows()->rowsInView(), [&](int row) { return entries.at(row).type != EntryType::Image || entries.picture(row); });
    }
    void check(const QString& what, QList<double> times, double limitMs)
    {
        std::ranges::sort(times);
        ::check(m_report, what, times[times.size() / 2], limitMs);
    }

    std::unique_ptr<QuickWindow> quick;

private:
    Report& m_report;
};

void fill(HistoryFile& file, int pinned, int newestPictures)
{
    Copies copies;
    const QList<QPair<QByteArray, QByteArray>> pictures = newestPictures > 0 ? largePictures() : QList<QPair<QByteArray, QByteArray>>();
    prepare(file, [&](HistoryStore& store) {
        StoreAccess::database(store).exec("PRAGMA synchronous = OFF");
        for (int i = 0; i < entryCount; ++i) {
            const int picture = i - (entryCount - newestPictures);
            const auto id = picture < 0
                ? store.add(copies.next())
                : store.add(pictureCopy(pictures[picture % pictures.size()].second + QByteArray::number(picture), {1920, 1080},
                                        pictures[picture % pictures.size()].first));
            if (!id)
                FAIL("copy " << i << " was not saved");
            if (i % (entryCount / std::max(1, pinned)) == 7 && pinned > 0 && !store.setPinned(id.value(), true))
                FAIL("entry " << i << " was not pinned");
        }
    });
}

qint64 residentBytes()
{
    QFile status("/proc/self/status");
    REQUIRE(status.open(QIODevice::ReadOnly));
    for (const QByteArray& line : status.readAll().split('\n')) {
        if (line.startsWith("VmRSS:"))
            return line.sliced(6).trimmed().split(' ').first().toLongLong() * 1'024;
    }
    return 0;
}

} // namespace

TEST_CASE("window performance with 100000 entries")
{
    Report report("window-performance.txt");
    limitProcessors(report);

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

    const auto check = [&](const QString& what, double ms, double limitMs) { ::check(report, what, ms, limitMs); };
    const auto shown = [&] {
        waitFor([&] { return test.window->isUpToDate(); });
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
    const auto searchForAll = [&] {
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
    };

    const auto scroll = [&] {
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
    };
    searchForAll();
    scroll();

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

    // Change with many entries loaded
    test.search()->clear();
    shown();
    quiet();
    scroll();
    Appearance now;
    const auto change = [&](const QString& what, const std::function<void()>& how) {
        how();
        clock.start();
        test.scheme.choose(now);
        shown();
        test.window->repaint();
        check(QStringLiteral("change of %1 with %2 entries loaded").arg(what).arg(test.list().rowCount()), static_cast<double>(clock.nsecsElapsed()) / 1e6, 500);
        quiet();
    };
    for (const TextSize size : {TextSize::Large, TextSize::Small, TextSize::Normal})
        change("the text size", [&] { now.textSize = size; });
    for (const Density density : {Density::Compact, Density::Spacious})
        change("the density", [&] { now.density = density; });
    for (const bool hasDetails : {false, true})
        change("the details", [&] { now.hasRowDetails = hasDetails; });
    for (const Theme theme : {Theme::Dark, Theme::System})
        change("the theme", [&] { now.theme = theme; });
    for (const bool hasPreview : {false, true})
        change("the preview", [&] { now.hasPreview = hasPreview; });

    // Window stays fast in the densest list
    report.line("small text, compact rows without details, no preview");
    test.scheme.choose({.textSize = TextSize::Small, .density = Density::Compact, .hasRowDetails = false, .hasPreview = false});
    searchForAll();
    scroll();
}

// There the largest entries stand at their whole height, so all of their lines are laid out at once.
TEST_CASE("Low preview performance")
{
    Report report("low-preview-performance.txt");
    limitProcessors(report);
    const QFont before = QApplication::font();
    const auto restore = qScopeGuard([&] { QApplication::setFont(before); });
    QFont font = before;
    font.setPixelSize(15);
    QApplication::setFont(font);
    WindowTest test;
    prepare(test.file, [](HistoryStore& store) {
        for (const Extreme& extreme : extremes())
            REQUIRE(store.add(extreme.copy));
        REQUIRE(store.add(textCopy("short")));
    });
    test.scheme.choose({.textSize = TextSize::Large});
    test.open();
    const auto* bar = test.child<QScrollArea>("previewScroll")->verticalScrollBar();
    PauseMeter pauses;
    for (const QSize size : {QSize(1'380, 900), QSize(900, 400)}) {
        const bool isLow = size.height() == 400;
        test.window->setMinimumSize(size);
        test.window->resize(size);
        REQUIRE(eventually([&] { return test.window->size() == size; }));
        for (int row = 1; row < test.list().rowCount(); ++row) {
            QList<double> times;
            for (int run = 0; run < 5; ++run) {
                test.view()->setCurrentIndex(test.list().index(0));
                REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
                QTest::qWait(50);
                pauses.restart();
                test.view()->setCurrentIndex(test.list().index(row));
                REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
                QTest::qWait(50);
                times << static_cast<double>(pauses.longestMs());
            }
            CHECK(isLow == (bar->maximum() > 0));
            std::ranges::sort(times);
            check(report, QStringLiteral("%1 window, preview of \"%2\", longest pause").arg(isLow ? "low" : "large", test.list().at(row).title.left(20)), times.last(), 300);
        }
    }
}

TEST_CASE("Small window opens fast")
{
    Report report("quick-performance.txt");
    limitProcessors(report);
    QuickMeasurement test(report);
    fill(test.file, 120, 0);
    test.begin();
    const Copies copies;
    QList<double> openings, searches;
    PauseMeter pauses;
    qint64 longest = 0;
    for (int run = 0; run < 10; ++run) {
        QElapsedTimer clock;
        pauses.restart();
        clock.start();
        test.quick->open();
        test.shown();
        openings << static_cast<double>(clock.nsecsElapsed()) / 1e6;
        QTest::qWait(100);
        clock.start();
        test.field()->insert(copies.words().at(run % 3).left(4));
        waitFor([&] { return test.quick->isUpToDate(); });
        searches << static_cast<double>(clock.nsecsElapsed()) / 1e6;
        QTest::qWait(50);
        test.quick->close();
        QTest::qWait(50);
        longest = std::max(longest, pauses.longestMs());
    }
    test.check("small window until the first entries", openings, 300);
    test.check("  search", searches, 700);
    check(report, "  longest pause", static_cast<double>(longest), 100);
}

TEST_CASE("Small window full of pictures")
{
    Report report("quick-performance-pictures.txt");
    limitProcessors(report);
    QuickMeasurement test(report);
    fill(test.file, 0, 100);
    test.begin();
    QList<double> openings, thumbnails;
    PauseMeter pauses;
    qint64 longest = 0;
    for (int run = 0; run < 10; ++run) {
        QElapsedTimer clock;
        pauses.restart();
        clock.start();
        test.quick->open();
        test.shown();
        openings << static_cast<double>(clock.nsecsElapsed()) / 1e6;
        clock.start();
        waitFor([&] { return test.isComplete(); });
        thumbnails << static_cast<double>(clock.nsecsElapsed()) / 1e6;
        test.quick->close();
        QTest::qWait(50);
        longest = std::max(longest, pauses.longestMs());
    }
    test.check("small window until the first entries", openings, 300);
    test.check("  until all thumbnails in view", thumbnails, 1'000);
    check(report, "  longest pause", static_cast<double>(longest), 100);
}

TEST_CASE("window performance with pictures and files")
{
    Report report("window-performance-pictures.txt");
    limitProcessors(report);
    const auto check = [&](const QString& what, double ms, double limitMs) { ::check(report, what, ms, limitMs); };

    WindowTest test;
    test.file = HistoryFile(QStringLiteral("performance-XXXXXX"));
    Copies copies;
    QElapsedTimer clock;
    clock.start();
    {
        const QList<QPair<QByteArray, QByteArray>> pictures = largePictures();
        for (const auto& [name, data] : pictures)
            report.line(QStringLiteral("picture of 1920 x 1080, %1, %2 KB").arg(QString::fromLatin1(name)).arg(data.size() / 1'000));
        int number = 0;
        prepare(test.file, [&](HistoryStore& store) {
            StoreAccess::database(store).exec("PRAGMA synchronous = OFF");
            for (int i = 0; i < entryCount; ++i) {
                NewEntry copy = copies.next();
                if (copy.imageSize) { // each is another one because of what stands behind its end
                    const auto& [name, data] = pictures[number % 20 == 19 ? 7 : number % 7];
                    copy.formats = {{name, data + QByteArray::number(++number)}};
                    copy.imageSize = QSize(1920, 1080);
                }
                if (!store.add(copy))
                    FAIL("copy " << i << " was not saved");
            }
        });
        report.line(QStringLiteral("filled with %1 pictures in %2 s").arg(number).arg(clock.elapsed() / 1'000));
    }

    const auto shown = [&] {
        waitFor([&] { return test.window->isUpToDate(); });
        test.view()->viewport()->repaint();
    };
    const auto quiet = [&] {
        REQUIRE(eventually([&] { return test.window->isPreviewUpToDate() && !test.label("count").isEmpty(); }, 20'000));
        QTest::qWait(50);
    };
    // Whether every picture in view has its thumbnail.
    const auto complete = [&] {
        for (const int row : test.view()->rowsInView()) {
            if (test.list().at(row).type == EntryType::Image && !test.list().picture(row))
                return false;
        }
        return true;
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
    for (const QString& words : {copies.words().constFirst(), QString("ра")}) {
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
            if (run > 0)
                times << static_cast<double>(clock.nsecsElapsed()) / 1e6;
            longest = std::max(longest, pauses.longestMs());
        }
        std::ranges::sort(times);
        check(QStringLiteral("search \"%1\"").arg(words), times[2], words.size() >= 3 ? 700 : 2'500);
        check("  longest pause", static_cast<double>(longest), 100);
    }
    test.search()->clear();
    shown();
    quiet();

    QList<double> filterTimes;
    for (int run = 0; run < 6; ++run) {
        test.click("chipAll");
        shown();
        quiet();
        clock.start();
        test.click("chipPictures");
        shown();
        if (run > 0)
            filterTimes << static_cast<double>(clock.nsecsElapsed()) / 1e6;
    }
    std::ranges::sort(filterTimes);
    check("filter by pictures", filterTimes[2], 700);
    quiet();
    waitFor(complete);

    // All 2,000 pictures, with five rests on the way.
    const qint64 before = residentBytes();
    QScrollBar* bar = test.view()->verticalScrollBar();
    const int rowHeight = test.view()->visualRect(test.list().index(1)).height();
    QList<double> rests;
    pauses.restart();
    for (int rest = 1; rest <= 5; ++rest) {
        clock.start();
        while (bar->value() < rest * rowHeight * 390) {
            REQUIRE(clock.elapsed() < 60'000);
            bar->setValue(bar->value() + bar->pageStep());
            QTest::qWait(5);
        }
        CHECK_FALSE(complete());
        clock.start();
        waitFor(complete);
        rests << static_cast<double>(clock.nsecsElapsed()) / 1e6;
    }
    CHECK(test.list().rowCount() >= 1'950);
    std::ranges::sort(rests);
    report.line(QStringLiteral("for information, slowest thumbnails of all rows in view: %1 ms").arg(rests.last(), 0, 'f', 0));
    check("thumbnails of all rows in view after scrolling", rests[2], 2'000);
    check("  longest pause", static_cast<double>(pauses.longestMs()), 100);

    test.view()->setCurrentIndex(test.list().index(0));
    test.view()->scrollToTop();
    quiet();
    waitFor(complete);
    auto* picture = test.child<PictureView>("picture");
    waitFor([&] { return picture->hasPicture(); });
    QHash<QString, QList<double>> large;
    pauses.restart();
    for (int row = 1; row <= 60; ++row) {
        clock.start();
        test.view()->setCurrentIndex(test.list().index(row));
        waitFor([&] { return test.window->isPreviewUpToDate() && picture->hasPicture(); });
        test.child("picture")->repaint();
        const EntrySummary& entry = test.list().at(row);
        large[QStringLiteral("%1, %2 MB").arg(QString::fromLatin1(entry.imageFormat)).arg(static_cast<double>(entry.size) / 1e6, 0, 'f', 1)]
            << static_cast<double>(clock.nsecsElapsed()) / 1e6;
        QTest::qWait(20);
    }
    for (auto [kind, times] : large.asKeyValueRange()) {
        std::ranges::sort(times);
        check(QStringLiteral("large picture, %1").arg(kind), times[times.size() / 2], 500);
    }
    check("  longest pause", static_cast<double>(pauses.longestMs()), 100);

    // A recorded copy does not wait for the pictures.
    QList<double> saved;
    for (int copy = 0; copy < 5; ++copy) {
        bar->setValue((copy + 1) * rowHeight * 100);
        QTest::qWait(130);
        clock.start();
        bool isSaved = false;
        test.service->add(textCopy(QString("copy %1").arg(copy), QDateTime::currentMSecsSinceEpoch()), test.window.get(), [&](const Result<qint64>&) { isSaved = true; });
        waitFor([&] { return isSaved; });
        saved << static_cast<double>(clock.nsecsElapsed()) / 1e6;
    }
    std::ranges::sort(saved);
    check("a copy saved while thumbnails load", saved[2], 100);
    check("the slowest of them", saved[4], 500);

    // Entry by entry, through pictures and through everything.
    for (const char* chip : {"chipPictures", "chipFiles", "chipAll"}) {
        test.click("chipAll");
        shown();
        test.click(chip);
        shown();
        test.view()->setCurrentIndex(test.list().index(0));
        quiet();
        qint64 ordinary = 0, largeText = 0;
        for (int step = 0; step < 200; ++step) {
            const auto isLargeText = [&] {
                const EntrySummary& entry = test.list().at(test.view()->currentIndex().row());
                return entry.type == EntryType::Text && entry.size > 20'000;
            };
            const bool wasLarge = isLargeText();
            pauses.restart();
            test.press(Qt::Key_Down);
            if (step % 2 == 0)
                REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
            else
                QTest::qWait(10);
            qint64& longest = wasLarge || isLargeText() ? largeText : ordinary;
            longest = std::max(longest, pauses.longestMs());
        }
        check(QStringLiteral("entry by entry, %1, longest pause").arg(QString::fromLatin1(chip)), static_cast<double>(ordinary), 100);
        if (largeText > 0)
            check("  at large texts", static_cast<double>(largeText), 300);
    }
    report.line(QStringLiteral("memory: %1 MB before scrolling, %2 MB at the end; %3 thumbnails kept")
                    .arg(before / 1'000'000).arg(residentBytes() / 1'000'000).arg(test.window->contents().pictureCount()));
}

namespace {

void fillWithCopies(const HistoryFile& file, Report& report)
{
    Copies copies;
    QElapsedTimer clock;
    clock.start();
    prepare(file, [&](HistoryStore& store) {
        StoreAccess::database(store).exec("PRAGMA synchronous = OFF");
        for (int i = 0; i < entryCount; ++i) {
            if (!store.add(copies.next()))
                FAIL("copy " << i << " was not saved");
        }
    });
    report.line(QStringLiteral("filled in %1 s").arg(clock.elapsed() / 1'000));
}

} // namespace

TEST_CASE("Copies while much is erased")
{
    Report report("erasing-while-copying.txt");
    limitProcessors(report);
    WindowTest test;
    test.file = HistoryFile(QStringLiteral("performance-XXXXXX"));
    fillWithCopies(test.file, report);
    test.open();
    QTest::qWait(1'000);

    Overview last;
    QObject::connect(test.service.get(), &HistoryService::waitingChanged, test.window.get(), [&](const Overview& now) { last = now; });
    PauseMeter pauses;
    QElapsedTimer clock, whole;
    KeepRules rules;
    rules.entries = 10'000;
    qint64 hiddenAfter = -1;
    whole.start();
    test.service->applyLimits(rules, 1, test.window.get(), [&](const Result<qint64>& count) {
        CHECK(valueOf(count) == 90'000);
        hiddenAfter = whole.elapsed();
    });
    QList<double> times;
    for (int copy = 0; copy < 30; ++copy) {
        // The first ones come while entries are hidden, the others while they are erased.
        QTest::qWait(copy < 8 ? 40 : 700 + copy * 60);
        clock.start();
        bool isSaved = false;
        test.service->add(textCopy(QStringLiteral("copy %1").arg(copy), QDateTime::currentMSecsSinceEpoch()), test.window.get(),
                          [&](const Result<qint64>& result) { isSaved = result.ok(); });
        waitFor([&] { return isSaved; });
        times << static_cast<double>(clock.nsecsElapsed()) / 1e6;
    }
    std::ranges::sort(times);
    report.line(QStringLiteral("hidden after %1 ms; %2 still waiting after the last copy, %3 s").arg(hiddenAfter).arg(last.waiting.entries).arg(whole.elapsed() / 1'000));
    check(report, "copy saved, median", times[15], 1'000);
    check(report, "copy saved, the slowest", times.last(), 1'000);
    check(report, "longest pause of the window", static_cast<double>(pauses.longestMs()), 100);
    // For information: how long it takes when nobody wants anything.
    whole.start();
    while (last.waiting.entries > 0 && whole.elapsed() < 90'000)
        QTest::qWait(50);
    report.line(QStringLiteral("for information, the rest without any request: %1 s, %2 left").arg(whole.elapsed() / 1'000).arg(last.waiting.entries));
}

TEST_CASE("Program with 100000 entries is excluded")
{
    Report report("excluding.txt");
    limitProcessors(report);
    const Program program{"org.example.notes", "Notes"};
    const QTemporaryDir programs;
    for (int i = 0; i < 1'000; ++i) {
        QFile file(programs.filePath(QStringLiteral("org.example.program%1.desktop").arg(i)));
        REQUIRE(file.open(QIODevice::WriteOnly));
        file.write("[Desktop Entry]\nType=Application\nName=Program " + QByteArray::number(i) + "\n");
    }
    SettingsTest test;
    test.file = HistoryFile(QStringLiteral("performance-XXXXXX"));
    test.outside.readPrograms = [&] { return recorder::DesktopEntries::read({programs.path()}, {"en"}); };
    prepare(test.file, [&](HistoryStore& store) {
        StoreAccess::database(store).exec("PRAGMA synchronous = OFF");
        for (int i = 0; i < entryCount; ++i) {
            NewEntry copy = textCopy(QStringLiteral("note %1").arg(i), i + 1);
            copy.program = program;
            if (!store.add(copy))
                FAIL("copy " << i << " was not saved");
        }
    });
    test.open();
    test.openSettings(SettingsPage::Privacy);
    QTest::qWait(1'000);

    PauseMeter pauses;
    const auto list = [&] { return test.dialog()->findChild<QListWidget*>("programs"); };
    test.part<QPushButton>("addProgram")->click();
    waitFor([&] { return test.dialog() && list()->count() == 1'003; }); // with two headings
    check(report, "1000 programs on offer, longest pause", static_cast<double>(pauses.longestMs()), 100);
    pauses.restart();
    typeInto(test.dialog()->findChild<QLineEdit*>("programSearch"), "notes");
    waitFor([&] { return list()->count() == 2; });
    check(report, "search in them, longest pause", static_cast<double>(pauses.longestMs()), 100);

    pauses.restart();
    test.answer("choose");
    CHECK(test.question().contains(Wording(Language::Russian).number(entryCount)));
    test.answer("delete");
    waitFor([&] { return test.retention->overview() && test.retention->overview()->total == 0; }, 60'000);
    check(report, "its 100000 entries are hidden, longest pause", static_cast<double>(pauses.longestMs()), 100);
}

TEST_CASE("Deleting everything is quick")
{
    Report report("deleting-everything.txt");
    limitProcessors(report);
    WindowTest test;
    test.file = HistoryFile(QStringLiteral("performance-XXXXXX"));
    fillWithCopies(test.file, report);
    test.open();
    QTest::qWait(1'000);
    PauseMeter pauses;
    QElapsedTimer clock;
    clock.start();
    bool isEmpty = false, isSaved = false;
    test.service->startEmpty(test.window.get(), [&](const Result<Opening>& result) { isEmpty = valueOf(result).isEmptied; });
    test.service->add(textCopy("afterwards", 1), test.window.get(), [&](const Result<qint64>& result) { isSaved = result.ok(); });
    waitFor([&] { return isEmpty && isSaved; });
    check(report, "empty, and a copy saved", static_cast<double>(clock.elapsed()), 2'000);
    std::jthread overwriting([path = test.file.path()] {
        for (const QString& old : HistoryStore::replacedFiles(path))
            (void)HistoryStore::overwrite(old);
    });
    waitFor([&] { return HistoryStore::replacedFiles(test.file.path()).isEmpty(); }, 60'000);
    check(report, "the old file is gone", static_cast<double>(clock.elapsed()), 15'000);
    check(report, "longest pause of the window", static_cast<double>(pauses.longestMs()), 100);
}
