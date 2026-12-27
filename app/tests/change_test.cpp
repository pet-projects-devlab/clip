#include "helpers.hpp"
#include "program.hpp"
#include "window_fixture.hpp"

#include <QClipboard>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

const Clock someDay = [] { return QDateTime(QDate(2026, 12, 27), QTime(15, 0)); };

qint64 at(int day, int hour)
{
    return QDateTime(QDate(2026, 12, day), QTime(hour, 0)).toMSecsSinceEpoch();
}

// Two pinned entries, two of yesterday and two of today.
void fill(HistoryStore& store)
{
    const auto add = [&](const QString& text, int day, int hour, bool pinned) {
        const qint64 id = valueOf(store.add(textCopy(text, at(day, hour))));
        if (pinned)
            REQUIRE(store.setPinned(id, true));
    };
    add("pinned old", 1, 9, true);
    add("yesterday 1", 26, 9, false);
    add("pinned new", 26, 10, true);
    add("yesterday 2", 26, 11, false);
    add("today 1", 27, 9, false);
    add("today 2", 27, 10, false);
}

const QStringList everything{"pinned new", "pinned old", "today 2", "today 1", "yesterday 2", "yesterday 1"};

// What the history says, read without the window.
QStringList stored(WindowTest& test, bool pinnedOnly = false)
{
    REQUIRE(eventually([&] { return !test.service->hasWaitingChanges(); }));
    std::atomic<bool> done = false;
    QStringList result;
    Query query;
    query.pinnedOnly = pinnedOnly;
    test.service->occupy([&](HistoryStore* store) {
        result = titles(valueOf(store->page(query, 1'000)));
        done = true;
    });
    REQUIRE(eventually([&] { return done.load(); }));
    return result;
}

QString headingAbove(const WindowTest& test, int row)
{
    for (; row >= 0; --row) {
        if (const QString heading = test.list().data(test.list().index(row), EntryList::HeadingRole).toString(); !heading.isEmpty())
            return heading;
    }
    return {};
}

bool offersUndo(const WindowTest& test)
{
    return test.child("undoOffer")->isVisible();
}

} // namespace

TEST_CASE("Pinning moves the entry")
{
    WindowTest test;
    test.clock = someDay;
    prepare(test.file, fill);
    test.open();
    test.select("yesterday 2");
    const bool byButton = GENERATE(false, true);
    const auto pin = [&] { byButton ? test.click("pin") : test.press(Qt::Key_P, Qt::ControlModifier); };
    pin();
    CHECK(test.titles() == QStringList{"yesterday 2", "pinned new", "pinned old", "today 2", "today 1", "yesterday 1"});
    CHECK(test.selected() == u"yesterday 2");
    CHECK(headingAbove(test, 0) == u"Закреплённые");
    CHECK(test.child("pin")->toolTip().startsWith(u"Открепить"));
    CHECK(stored(test, true).contains("yesterday 2"));
    pin();
    CHECK(test.titles() == everything);
    CHECK(test.selected() == u"yesterday 2");
    CHECK(headingAbove(test, 4) == u"Вчера, 26 декабря");
    CHECK(test.child("pin")->toolTip().startsWith(u"Закрепить"));
    CHECK_FALSE(stored(test, true).contains("yesterday 2"));
}

TEST_CASE("Unpinned entry leaves the pinned filter")
{
    WindowTest test;
    prepare(test.file, fill);
    test.open();
    test.click("chipPinned");
    REQUIRE(test.settled());
    REQUIRE(test.titles() == QStringList{"pinned new", "pinned old"});
    test.press(Qt::Key_P, Qt::ControlModifier);
    CHECK(test.titles() == QStringList{"pinned old"});
    CHECK(test.selected() == u"pinned old");
    test.press(Qt::Key_P, Qt::ControlModifier);
    CHECK(test.child("message")->isVisible());
    CHECK(stored(test, true).isEmpty());
}

TEST_CASE("Old entry is unpinned in a long history")
{
    WindowTest test;
    prepare(test.file, [](HistoryStore& store) {
        const qint64 oldest = valueOf(store.add(textCopy("oldest")));
        REQUIRE(store.setPinned(oldest, true));
        for (int i = 0; i < 400; ++i)
            REQUIRE(store.add(textCopy(QString("entry %1").arg(i))));
    });
    test.open();
    test.select("oldest");
    test.press(Qt::Key_P, Qt::ControlModifier);
    CHECK(test.selected() == u"entry 399");
    CHECK_FALSE(test.titles().contains("oldest"));
}

TEST_CASE("Deletion can be undone")
{
    WindowTest test;
    test.clock = someDay;
    prepare(test.file, fill);
    test.open();
    test.select("pinned new");
    const bool byButton = GENERATE(false, true);
    if (byButton)
        test.click("delete");
    else
        test.press(Qt::Key_Delete);
    CHECK_FALSE(test.titles().contains("pinned new"));
    CHECK(test.selected() == u"pinned old");
    REQUIRE(eventually([&] { return offersUndo(test); }));
    CHECK(test.label("undoOffer") == u"Запись удалена");
    CHECK_FALSE(stored(test).contains("pinned new"));
    if (byButton)
        test.click("undoOfferButton");
    else
        test.press(Qt::Key_Z, Qt::ControlModifier);
    CHECK(eventually([&] { return test.titles() == everything; }));
    CHECK(test.selected() == u"pinned new");
    CHECK_FALSE(offersUndo(test));
    CHECK(stored(test, true).contains("pinned new"));
}

TEST_CASE("Undo before the deletion is confirmed")
{
    WindowTest test;
    prepare(test.file, fill);
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    Occupied store(*test.service);
    test.press(Qt::Key_Delete);
    test.press(Qt::Key_Delete);
    CHECK(test.titles().size() == 4);
    test.press(Qt::Key_Z, Qt::ControlModifier);
    store.release();
    CHECK(eventually([&] { return test.titles() == everything; }));
    CHECK(stored(test).size() == 6);
}

TEST_CASE("Undo is wanted when the window closes")
{
    WindowTest test;
    prepare(test.file, fill);
    test.open();
    test.press(Qt::Key_Delete);
    REQUIRE(eventually([&] { return offersUndo(test) && test.window->isPreviewUpToDate(); }));
    Occupied store(*test.service);
    test.press(Qt::Key_Delete);
    test.press(Qt::Key_Z, Qt::ControlModifier);
    test.window->close();
    store.release();
    CHECK(stored(test).size() == 6);
}

TEST_CASE("Failed undo is tried again after another search")
{
    WindowTest test;
    test.clock = someDay;
    prepare(test.file, fill);
    test.open();
    test.press(Qt::Key_Delete);
    REQUIRE(eventually([&] { return offersUndo(test); }));
    test.searchFor("yesterday");
    test.service->failNext(StoreError::Busy);
    test.press(Qt::Key_Z, Qt::ControlModifier);
    REQUIRE(eventually([&] { return test.child("changeFailed")->isVisible() && offersUndo(test); }));
    test.press(Qt::Key_Z, Qt::ControlModifier);
    REQUIRE(eventually([&] { return !offersUndo(test); }));
    CHECK(stored(test).contains("today 2"));
    REQUIRE(test.settled());
    CHECK(test.titles() == QStringList{"yesterday 2", "yesterday 1"});
}

TEST_CASE("Undone entry is selected in a list that was read again")
{
    WindowTest test;
    test.clock = someDay;
    prepare(test.file, fill);
    test.open();
    test.select("today 1");
    test.press(Qt::Key_Delete);
    REQUIRE(eventually([&] { return offersUndo(test) && test.window->isPreviewUpToDate(); }));
    test.service->occupy([](HistoryStore* store) { REQUIRE(store->remove({store->page({}, 100).value().last().id})); });
    test.select("yesterday 1");
    REQUIRE(eventually([&] { return !test.titles().contains("yesterday 1") && test.window->isPreviewUpToDate(); }));
    test.press(Qt::Key_Z, Qt::ControlModifier);
    REQUIRE(eventually([&] { return test.titles().contains("today 1") && test.window->isUpToDate(); }));
    CHECK(test.selected() == u"today 1");
}

TEST_CASE("Several deletions are undone together")
{
    WindowTest test;
    test.clock = someDay;
    test.timings.undoMs = 3'000; // instead of 10 seconds, the rest in proportion
    prepare(test.file, fill);
    test.open();
    test.press(Qt::Key_Delete);
    QTest::qWait(1'800);
    test.press(Qt::Key_Delete);
    QTest::qWait(1'800);
    test.press(Qt::Key_Delete);
    QTest::qWait(2'400);
    CHECK(offersUndo(test));
    CHECK(test.label("undoOffer") == u"Удалено записей: 3");
    CHECK(test.titles() == QStringList{"pinned new", "pinned old", "yesterday 1"});
    test.click("undoOfferButton");
    CHECK(eventually([&] { return test.titles() == everything; }));
    CHECK(stored(test).size() == 6);
}

TEST_CASE("Undo after another search")
{
    WindowTest test;
    test.clock = someDay;
    prepare(test.file, fill);
    test.open();
    test.press(Qt::Key_Delete);
    REQUIRE(eventually([&] { return offersUndo(test); }));
    test.searchFor("yesterday");
    test.click("undoOfferButton");
    REQUIRE(eventually([&] { return !offersUndo(test); }));
    CHECK(stored(test).contains("today 2"));
    REQUIRE(test.settled());
    CHECK(test.titles() == QStringList{"yesterday 2", "yesterday 1"});
    test.press(Qt::Key_Escape);
    REQUIRE(test.settled());
    CHECK(test.titles() == everything);
}

TEST_CASE("Undo time ends")
{
    WindowTest test;
    test.timings.undoMs = 400;
    prepare(test.file, [](HistoryStore& store) {
        REQUIRE(store.add(textCopy("stays")));
        REQUIRE(store.add(textCopy("geheimes wort")));
    });
    test.open();
    REQUIRE(test.file.allBytes().contains("geheimes"));
    test.press(Qt::Key_Delete);
    REQUIRE(eventually([&] { return offersUndo(test); }));
    CHECK(test.file.allBytes().contains("geheimes"));
    CHECK(eventually([&] { return !offersUndo(test); }));
    CHECK(eventually([&] { return !test.file.allBytes().contains("geheimes"); }));
    test.press(Qt::Key_Z, Qt::ControlModifier);
    CHECK(stored(test) == QStringList{"stays"});
}

TEST_CASE("Closing the window erases deleted entries")
{
    const HistoryFile file;
    prepare(file, [](HistoryStore& store) {
        REQUIRE(store.add(textCopy("geheimes wort")));
        REQUIRE(store.add(textCopy("kept")));
    });
    ClipApp program(file.path(), Language::Russian);
    QSignalSpy finished(&program, &ClipApp::finished);
    REQUIRE(program.start() == ClipApp::Start::Running);
    MainWindow& window = program.window();
    REQUIRE(eventually([&] { return window.isUpToDate(); }));
    auto* search = window.findChild<QLineEdit*>("search");
    QTest::keyClick(search, Qt::Key_Return);
    REQUIRE(eventually([] { return QApplication::clipboard()->ownsClipboard(); }));
    QTest::keyClick(search, Qt::Key_Down);
    QTest::keyClick(search, Qt::Key_Delete);
    if (GENERATE(false, true)) // else the deletion is not even confirmed
        REQUIRE(eventually([&] { return window.findChild<QLabel*>("undoOffer")->isVisible(); }));
    window.close();
    CHECK(eventually([&] { return !file.allBytes().contains("geheimes"); }));
    CHECK(finished.isEmpty());

    program.activate({});
    REQUIRE(eventually([&] { return window.isUpToDate(); }));
    CHECK_FALSE(window.findChild<QLabel*>("undoOffer")->isVisible());
    QTest::keyClick(search, Qt::Key_Z, Qt::ControlModifier);
    QTest::qWait(100);
    CHECK(window.findChild<EntryView*>("list")->model()->rowCount() == 1);
}

TEST_CASE("Entry that is gone when it is changed")
{
    WindowTest test;
    test.clock = someDay;
    prepare(test.file, fill);
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    std::atomic<bool> gone = false;
    test.service->occupy([&](HistoryStore* store) {
        gone = store->remove({store->page({}, 1).value().first().id}).ok();
    });
    REQUIRE(eventually([&] { return gone.load(); }));
    const QStringList rest{"pinned new", "pinned old", "today 1", "yesterday 2", "yesterday 1"};
    if (GENERATE(false, true)) {
        test.press(Qt::Key_P, Qt::ControlModifier);
        CHECK(eventually([&] { return test.child("changeFailed")->isVisible(); }));
        CHECK(test.label("changeFailed") == u"Не удалось закрепить: записи больше нет");
    } else {
        test.press(Qt::Key_Delete);
        REQUIRE(eventually([&] { return offersUndo(test); }));
        test.press(Qt::Key_Z, Qt::ControlModifier);
        CHECK(eventually([&] { return !offersUndo(test); }));
    }
    CHECK(eventually([&] { return test.window->isUpToDate() && test.titles() == rest; }));
    CHECK(test.selected() == u"today 1");
}
