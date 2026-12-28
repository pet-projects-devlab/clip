#include "recording_window_fixture.hpp"

#include <QScrollBar>
#include <QSet>
#include <QTextEdit>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

const qint64 yesterday = QDateTime::currentDateTime().addDays(-1).toMSecsSinceEpoch();

void fill(HistoryStore& store)
{
    for (int i = 1; i <= 60; ++i)
        REQUIRE(store.add(textCopy(QString("entry %1").arg(i), yesterday)));
}

QString heading(const WindowTest& test, int row)
{
    return test.list().index(row).data(EntryList::HeadingRole).toString();
}

// Where the rows are that can be seen.
QMap<QString, int> places(const WindowTest& test)
{
    QMap<QString, int> result;
    for (int row = 0; row < test.list().rowCount(); ++row) {
        const QRect area = test.view()->visualRect(test.list().index(row));
        if (area.intersects(test.view()->viewport()->rect()))
            result[test.list().at(row).title] = area.top();
    }
    return result;
}

} // namespace

TEST_CASE("New copy while the window is open")
{
    RecordingWindow test;
    prepare(test.file, fill);
    test.open();
    test.connectRecorder();
    SECTION("the list is scrolled")
    {
        test.select("entry 30");
        QTest::qWait(100);
        test.view()->verticalScrollBar()->setValue(test.view()->verticalScrollBar()->value() + 7);
        const auto before = places(test);
        REQUIRE(before.size() > 5);
        REQUIRE_FALSE(before.contains("entry 60"));
        QElapsedTimer clock;
        clock.start();
        test.copy("new");
        CHECK(eventually([&] { return test.list().at(0).title == u"new"; }, 1'000));
        CHECK(clock.elapsed() <= 1'000);
        CHECK(places(test) == before);
        CHECK(test.selected() == u"entry 30");
        CHECK(eventually([&] { return test.label("count") == u"61 запись"; }));
        CHECK(test.window->isPreviewUpToDate());
        CHECK(places(test) == before);
    }
    SECTION("the list stands at its top")
    {
        test.copy("new");
        CHECK(eventually([&] { return places(test).contains("new"); }, 1'000));
        CHECK(test.selected() == u"entry 60");
    }
    SECTION("more at once than are asked for")
    {
        for (int i = 1; i <= 45; ++i)
            test.copy("new " + QString::number(i));
        CHECK(eventually([&] { return test.list().rowCount() >= 100 && test.titles().first() == u"new 45"; }));
        CHECK(test.selected() == u"entry 60");
        REQUIRE(test.titles().size() >= 45);
        for (int i = 0; i < 45; ++i)
            CHECK(test.titles()[i] == "new " + QString::number(45 - i));
        CHECK(test.titles()[45] == u"entry 60");
    }
    SECTION("more at once while the list is scrolled")
    {
        test.select("entry 30");
        QTest::qWait(100);
        const auto before = places(test);
        for (int i = 1; i <= 45; ++i)
            test.copy("new " + QString::number(i));
        CHECK(eventually([&] { return test.titles().first() == u"new 45" && test.settled(); }));
        CHECK(places(test) == before);
        CHECK(test.selected() == u"entry 30");
    }
    CHECK(heading(test, 0).startsWith("Сегодня, "));
    const auto older = test.titles().indexOf("entry 60");
    CHECK(heading(test, static_cast<int>(older)).startsWith("Вчера, "));
    CHECK(test.titles().removeDuplicates() == 0);
}

TEST_CASE("First copy in an empty history")
{
    RecordingWindow test;
    test.open();
    test.connectRecorder();
    REQUIRE(test.child("message")->isVisible());
    test.copy("first");
    CHECK(eventually([&] { return test.titles() == QStringList{"first"} && test.selected() == u"first"; }, 1'000));
    CHECK_FALSE(test.child("message")->isVisible());
    CHECK(eventually([&] { return test.window->isPreviewUpToDate(); }));
}

TEST_CASE("New copy during a search")
{
    RecordingWindow test;
    prepare(test.file, fill);
    test.open();
    test.connectRecorder();
    test.searchFor("entry 5");
    const auto before = test.titles().size(); // 5, 15, 25, 35, 45 and 50 to 59
    REQUIRE(before == 15);
    test.copy("something else");
    test.copy("entry 500");
    CHECK(eventually([&] { return test.titles().value(0) == u"entry 500"; }, 1'000));
    CHECK(test.titles().size() == before + 1);
    CHECK(eventually([&] { return test.label("count") == u"Найдено 16 из 62"; }));

    // Also one that is saved while the list is on its way.
    {
        const Occupied busy(*test.service);
        test.type("0");
        test.copy("entry 5000");
        QTest::qWait(test.timings.searchDelayMs + 100);
    }
    CHECK(eventually([&] { return test.titles() == QStringList{"entry 5000", "entry 500", "entry 50"}; }));
}

TEST_CASE("Repeated copy moves its entry")
{
    RecordingWindow test;
    prepare(test.file, [](HistoryStore& store) {
        fill(store);
        REQUIRE(store.add(formattedCopy("formatted", "<b>first</b>", yesterday)));
        REQUIRE(store.add(textCopy("entry 61", yesterday)));
        REQUIRE(store.setPinned(valueOf(store.add(textCopy("pinned", yesterday))), true));
        REQUIRE(store.setPinned(valueOf(store.add(textCopy("pinned later", yesterday))), true));
    });
    test.open();
    test.connectRecorder();
    test.select("formatted");
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    test.copy(formattedCopy("formatted", "<b>second</b>", QDateTime::currentMSecsSinceEpoch()));
    CHECK(eventually([&] { return test.titles().value(2) == u"formatted"; }, 1'000));
    CHECK(test.titles().count("formatted") == 1);
    CHECK(test.titles().size() == 64);
    CHECK(heading(test, 2).startsWith("Сегодня, "));
    CHECK(heading(test, 3).startsWith("Вчера, "));
    CHECK(test.selected() == u"formatted");
    CHECK(eventually([&] { return test.child<PreviewView>("previewText")->toPlainText() == u"second"; }));

    test.copy("pinned");
    CHECK(eventually([&] { return test.titles().value(0) == u"pinned"; }, 1'000));
    CHECK(test.titles().value(1) == u"pinned later");
    CHECK(test.titles().count("pinned") == 1);
    CHECK(test.selected() == u"formatted");
}

TEST_CASE("Deleted entry that is copied again")
{
    RecordingWindow test;
    prepare(test.file, fill);
    test.open();
    test.connectRecorder();
    test.select("entry 59");
    test.press(Qt::Key_Delete);
    REQUIRE(eventually([&] { return test.child("undoOffer")->isVisible(); }));
    test.copy("entry 59");
    REQUIRE(eventually([&] { return test.titles().value(0) == u"entry 59"; }, 1'000));
    CHECK_FALSE(test.child("undoOffer")->isVisible()); // there is nothing left to undo
    test.press(Qt::Key_Z, Qt::ControlModifier);
    QTest::qWait(300);
    CHECK_FALSE(test.child("changeFailed")->isVisible());
    CHECK(test.titles().count("entry 59") == 1);
    CHECK(test.titles().size() == 60);
    REQUIRE(eventually([&] { return test.label("count") == u"60 записей"; }));
}

TEST_CASE("Failed look for new copies")
{
    RecordingWindow test;
    prepare(test.file, fill);
    test.open();
    test.connectRecorder();
    test.copy("first");
    REQUIRE(eventually([&] { return test.titles().value(0) == u"first"; }));
    QObject::connect(test.recording.get(), &Recording::saved, test.window.get(), [&] { test.service->failNext(StoreError::Busy); },
                     Qt::SingleShotConnection);
    test.copy("second"); // the window looks a little later, because it has just looked
    REQUIRE(eventually([&] { return test.child("readFailed")->isVisible(); }));
    test.copy("third");
    REQUIRE(eventually([&] { return test.titles().value(0) == u"third"; }));
    CHECK(test.titles().value(1) == u"second");
    CHECK_FALSE(test.child("readFailed")->isVisible());
}

TEST_CASE("window performance during many copies")
{
    RecordingWindow test;
    prepare(test.file, fill);
    test.open();
    test.connectRecorder();
    QTest::qWait(200);
    PauseMeter meter;
    for (int i = 1; i <= 100; ++i) {
        test.copy("quick " + QString::number(i));
        QTest::qWait(10);
    }
    CHECK(eventually([&] { return test.titles().value(0) == u"quick 100"; }));
    CHECK(test.label("count") == u"160 записей");
    std::printf("100 copies in quick succession: longest pause of the window %lld ms\n", static_cast<long long>(meter.longestMs()));
    CHECK(meter.longestMs() <= 100);
    CHECK(test.selected() == u"entry 60");
}

TEST_CASE("Window closed and opened while a copy is being saved")
{
    RecordingWindow test;
    prepare(test.file, fill);
    test.open();
    test.connectRecorder();
    {
        const Occupied busy(*test.service);
        test.copy("new");
        REQUIRE(eventually([&] { return test.recording->waitingCopies() == 1; }));
        test.window->close();
        if (GENERATE(true, false))
            test.window->showFresh();
        QTest::qWait(100);
    }
    REQUIRE(eventually([&] { return test.recording->waitingCopies() == 0; }));
    test.window->showFresh();
    REQUIRE(eventually([&] { return test.settled() && test.titles().value(0) == u"new"; }));
    CHECK(test.titles().count("new") == 1);
    CHECK(test.titles().size() == 61);
}

TEST_CASE("window performance during a large copy")
{
    RecordingWindow test;
    prepare(test.file, fill);
    test.open();
    test.connectRecorder();
    const NewEntry large = textCopy(QString(60 * 1024 * 1024, u'x'));
    QTest::qWait(200);
    // The test sends it from the same thread, so only what follows is measured.
    test.copy(large);
    PauseMeter meter;
    REQUIRE(eventually([&] { return test.list().rowCount() == 61; }, 30'000));
    std::printf("copy of 60 MB: longest pause of the window %lld ms\n", static_cast<long long>(meter.longestMs()));
    CHECK(meter.longestMs() <= 1'000);
}

TEST_CASE("Open list follows")
{
    RecordingWindow test;
    prepare(test.file, [](HistoryStore& store) {
        for (int i = 1; i <= 60; ++i)
            REQUIRE(store.add(textCopy(QString("entry %1").arg(i), yesterday)));
    });
    QString kept = "entry 30";
    QStringList goes{"entry 32", "entry 5"};
    test.open();
    SECTION("the selected entry is in view") { test.select("entry 30"); }
    SECTION("the user has scrolled far below it")
    {
        test.select("entry 58");
        kept = "entry 58";
        goes = {"entry 59", "entry 5"};
        test.view()->verticalScrollBar()->setValue(test.view()->verticalScrollBar()->maximum() / 2);
    }
    SECTION("a search and a filter are set")
    {
        test.searchFor("entry 3"); // 3, 30 to 39
        test.click("chipText");
        REQUIRE(test.settled());
        test.select("entry 30");
    }
    QTest::qWait(150);
    const auto before = places(test);
    REQUIRE(before.size() > 5);
    std::atomic<int> hidden = 0;
    test.service->occupy([&hidden, goes](HistoryStore* store) {
        QList<HistoryStore::EntryAt> chosen;
        for (const EntrySummary& entry : listed(*store)) {
            if (goes.contains(entry.title))
                chosen << HistoryStore::EntryAt{entry.id, entry.position};
        }
        hidden = store->hide(chosen, HistoryStore::Reason::Limit).ok() ? static_cast<int>(chosen.size()) : -1;
    });
    REQUIRE(eventually([&] { return hidden != 0; }));
    REQUIRE(hidden == 2);
    QElapsedTimer clock;
    clock.start();
    emit test.service->entriesHidden();
    CHECK(eventually([&] { return !test.titles().contains(goes.first()) && test.settled(); }, 2'000));
    CHECK(clock.elapsed() < 2'000);
    CHECK_FALSE(test.titles().contains(goes.last()));
    CHECK(test.selected() == kept);
    CHECK(eventually([&] { return test.label("status").startsWith("58 "); }));
    // What is in view has not moved, but for the rows on one side of the one that has gone: they close the gap.
    REQUIRE_FALSE(before.contains(goes.last()));
    const bool wasInView = before.contains(goes.first());
    const int gap = before.value(goes.first()), height = test.view()->visualRect(test.view()->currentIndex()).height();
    const auto after = places(test);
    QSet<int> above, below;
    for (auto [title, top] : before.asKeyValueRange()) {
        if (after.contains(title))
            (wasInView && top > gap ? below : above) << after[title] - top;
    }
    if (wasInView)
        CHECK(((above == QSet{0} && below == QSet{-height}) || (above == QSet{height} && below == QSet{0})));
    else
        CHECK(above == QSet{0});
}

TEST_CASE("Selected entry is deleted")
{
    RecordingWindow test;
    prepare(test.file, [](HistoryStore& store) {
        for (int i = 1; i <= 10; ++i)
            REQUIRE(store.add(textCopy(QString("entry %1").arg(i), yesterday - (i == 5 ? 86'400'000 * 100LL : 0))));
    });
    test.open();
    test.select("entry 5");
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    HistoryStore::Range old;
    old.toMs = yesterday - 1;
    test.service->clear(old, test.window.get(), {});
    CHECK(eventually([&] { return !test.titles().contains("entry 5") && test.settled(); }, 2'000));
    CHECK((test.selected() == u"entry 4" || test.selected() == u"entry 6"));
    CHECK(eventually([&] { return test.window->isPreviewUpToDate(); }));
    CHECK(test.child<QTextEdit>("previewText")->toPlainText() == test.selected());
}
