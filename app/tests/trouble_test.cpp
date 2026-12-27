#include "recording_window_fixture.hpp"

#include <QClipboard>
#include <QFileInfo>
#include <QScrollBar>
#include <QTextEdit>

using namespace clip;
using namespace clip::app;
using namespace clip::handover;
using namespace clip::test;

namespace {

bool isShown(const WindowTest& test, const char* name) { return test.child(name)->isVisible(); }

QString nameOfKeptFile(const HistoryFile& file)
{
    for (const QString& name : file.names()) {
        if (!name.startsWith("history.db"))
            return file.folder() + '/' + name;
    }
    // Otherwise named after the history, but not one of its own files.
    for (const QString& name : file.names()) {
        if (name != u"history.db" && name != u"history.db-wal" && name != u"history.db-shm")
            return file.folder() + '/' + name;
    }
    return {};
}

} // namespace

TEST_CASE("Damaged history was set aside")
{
    WindowTest test;
    prepare(test.file, [](HistoryStore& store) { REQUIRE(store.add(textCopy("a"))); });
    overwrite(test.file.path(), 0, QByteArray(4'096, 'x'));
    test.open();
    const QString kept = nameOfKeptFile(test.file);
    REQUIRE(QFileInfo::exists(kept));
    CHECK(test.label("message") == u"История пуста");
    REQUIRE(isShown(test, "setAside"));
    CHECK(test.label("setAside") == "История была повреждена. Она сохранена в файле " + kept + ", начата новая.");
    test.type("a");
    test.press(Qt::Key_Escape);
    REQUIRE(test.settled());
    CHECK(isShown(test, "setAside"));
    test.click("setAsideDismiss");
    CHECK_FALSE(isShown(test, "setAside"));
}

TEST_CASE("Damage found while the window is open")
{
    RecordingWindow test;
    test.settings.replaceMs = 300;
    prepare(test.file, [](HistoryStore& store) {
        for (int i = 0; i < 30; ++i)
            REQUIRE(store.add(textCopy(QString("entry %1 ").arg(i) + QString(20'000, u'x'))));
    });
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    test.press(Qt::Key_Delete); // an offer that belongs to the damaged history
    REQUIRE(eventually([&] { return isShown(test, "undoOffer") && test.window->isPreviewUpToDate(); }));
    CHECK_FALSE(isShown(test, "damageFound"));
    overwrite(test.file.path(), 4'096, QByteArray(bytesOf(test.file.path()).size() - 4'096, '\xff'));
    test.press(Qt::Key_End);
    test.view()->setCurrentIndex(test.list().index(20));
    REQUIRE(eventually([&] { return isShown(test, "damageFound"); }));
    CHECK(test.label("damageFound") == u"Часть истории повреждена. Можно начать новую, повреждённый файл сохранится.");
    QTest::qWait(600); // no copy waits, so Clip does nothing by itself
    CHECK(test.list().rowCount() == 29);
    CHECK(nameOfKeptFile(test.file).isEmpty());

    test.click("damageFoundButton");
    REQUIRE(eventually([&] { return isShown(test, "setAside") && test.window->isUpToDate(); }));
    CHECK_FALSE(isShown(test, "damageFound"));
    CHECK_FALSE(isShown(test, "undoOffer"));
    CHECK(test.label("message") == u"История пуста");
    const QString kept = nameOfKeptFile(test.file);
    REQUIRE(QFileInfo::exists(kept));
    CHECK(test.label("setAside").contains(kept));
    std::atomic<bool> works = false;
    test.service->occupy([&](HistoryStore* store) { works = store && store->add(textCopy("new")).ok(); });
    CHECK(eventually([&] { return works.load(); }));
}

TEST_CASE("Clip goes on by itself after damage")
{
    CHECK(Recording::Settings().replaceMs == 120'000);
    RecordingWindow test;
    test.settings.replaceMs = 1'500;
    prepare(test.file, [](HistoryStore& store) {
        for (int i = 0; i < 30; ++i)
            REQUIRE(store.add(textCopy(QString("entry %1 ").arg(i) + QString(20'000, u'x'))));
    });
    test.open();
    test.connectRecorder();
    std::atomic<bool> isForgotten = false;
    test.service->occupy([&](HistoryStore* store) {
        StoreAccess::database(*store).exec("PRAGMA shrink_memory");
        isForgotten = true;
    });
    REQUIRE(eventually([&] { return isForgotten.load(); }));
    overwrite(test.file.path(), 4'096, QByteArray(bytesOf(test.file.path()).size() - 4'096, '\xff'));
    test.copy("after the damage");
    // If the window has met the damage first, this replaces its shorter notice.
    REQUIRE(eventually([&] {
        return isShown(test, "damageFound")
            && test.label("damageFound") == u"Часть истории повреждена. Через 2 минуты или при закрытии окна Clip сам начнёт новую, "
                                            u"повреждённый файл сохранится.";
    }));
    CHECK(test.says("Запись не работает: история повреждена"));
    QTest::qWait(500);
    CHECK(test.recording->waitingCopies() == 1);
    CHECK(nameOfKeptFile(test.file).isEmpty());
    CHECK(test.list().rowCount() == 30);

    SECTION("when the time is over") {}
    SECTION("when the button is pressed") { test.click("damageFoundButton"); }
    SECTION("when the window is closed")
    {
        test.window->close();
        REQUIRE(eventually([&] { return test.recording->waitingCopies() == 0; }, 800));
        test.window->showFresh();
    }
    SECTION("when Clip is quit")
    {
        QSignalSpy finished(test.recording.get(), &Recording::finished);
        test.window->close();
        test.recording->finish(5'000);
        test.recorder->send(Goodbye{});
        test.recorder->close();
        REQUIRE(eventually([&] { return finished.size() == 1; }));
        test.window->showFresh();
    }
    REQUIRE(eventually([&] { return isShown(test, "setAside") && test.settled() && test.titles().size() == 1; }));
    CHECK(test.titles() == QStringList{"after the damage"});
    CHECK_FALSE(isShown(test, "damageFound"));
    CHECK(test.label("setAside").contains(nameOfKeptFile(test.file)));
    CHECK_FALSE(test.recording->trouble());
}

TEST_CASE("History cannot be opened")
{
    struct Case {
        const char* name;
        std::function<void(WindowTest&)> cause;
        std::function<void(WindowTest&)> remove; // none: trying again would not help
        QString message;
    };
    WindowTest test;
    std::unique_ptr<OtherProcess> other;
    const Case cases[] = {
        {"newer", [](WindowTest& t) { Database(t.file.path(), SQLITE_OPEN_READWRITE).exec("PRAGMA user_version = 99"); }, {},
         "История создана более новой версией Clip. Обновите Clip."},
        {"foreign", [](WindowTest& t) {
             REQUIRE(QFile::remove(t.file.path()));
             Database(t.file.path(), SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE).exec("CREATE TABLE notes(text)");
         }, {}, "Файл " + test.file.path() + " не является историей Clip."},
        {"no access", [](WindowTest& t) { setMode(t.file.path(), 0); }, [](WindowTest& t) { setMode(t.file.path(), 0600); },
         "Нет доступа к файлу " + test.file.path() + "."},
        {"busy", [&](WindowTest& t) {
             other = std::make_unique<OtherProcess>(t.file.path(), "PRAGMA locking_mode = EXCLUSIVE; BEGIN EXCLUSIVE");
             other->begin();
         }, [&](WindowTest&) { other->finish(); }, "История занята другой программой."},
        {"full", [](WindowTest& t) { t.beforeOpening = [](HistoryService& service) { service.failNext(StoreError::DiskFull); }; },
         [](WindowTest&) {}, "На диске нет места."},
    };
    const Case& now = cases[GENERATE(0, 1, 2, 3, 4)];
    INFO(now.name);
    REQUIRE(::geteuid() != 0);
    prepare(test.file, [](HistoryStore& store) { REQUIRE(store.add(textCopy("a"))); });
    QApplication::clipboard()->setText("before");
    now.cause(test);
    test.create();
    REQUIRE(eventually([&] { return isShown(test, "message"); }, 10'000));
    CHECK(test.label("message") == now.message);
    CHECK(isShown(test, "messageButton") == static_cast<bool>(now.remove));
    // Nothing happens here as long as there is no history.
    test.type("a");
    test.press(Qt::Key_Return);
    test.press(Qt::Key_Escape);
    CHECK(test.label("message") == now.message);
    if (!now.remove)
        return;
    CHECK(test.child<QPushButton>("messageButton")->text() == u"Повторить");
    now.remove(test);
    test.click("messageButton");
    REQUIRE(test.settled());
    QTest::qWait(100);
    CHECK(QApplication::clipboard()->text() == u"before"); // the key from then is forgotten
    CHECK(test.titles() == QStringList{"a"});
    CHECK_FALSE(isShown(test, "message"));
}

TEST_CASE("History opens but cannot be read")
{
    WindowTest test;
    prepare(test.file, [](HistoryStore& store) { REQUIRE(store.add(textCopy("a"))); });
    test.beforeOpening = [](HistoryService& service) { service.failNext(StoreError::DiskFull); };
    test.create();
    REQUIRE(eventually([&] { return isShown(test, "messageButton"); }));
    test.click("messageButton");
    test.service->failNext(StoreError::Busy); // the first list
    REQUIRE(eventually([&] { return isShown(test, "readFailed"); }));
    CHECK_FALSE(isShown(test, "message"));
    CHECK_FALSE(isShown(test, "messageButton"));
    test.click("readFailedButton");
    REQUIRE(test.settled());
    CHECK(test.titles() == QStringList{"a"});
}

TEST_CASE("List that stays after a failed search can be used")
{
    WindowTest test;
    prepare(test.file, [](HistoryStore& store) {
        for (int i = 0; i < 250; ++i)
            REQUIRE(store.add(textCopy(QString("entry %1").arg(i))));
    });
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    QApplication::clipboard()->setText("before");
    const auto fail = [&](StoreError error) {
        test.type("1");
        QTest::qWait(test.timings.searchDelayMs - 100); // the preview has been read
        test.service->failNext(error);
        REQUIRE(eventually([&] { return isShown(test, "readFailed") || isShown(test, "damageFound"); }));
    };
    const auto pasted = [] { return QApplication::clipboard()->text(); };

    SECTION("scrolling loads the rest of it")
    {
        fail(StoreError::Busy);
        REQUIRE(eventually([&] {
            test.view()->verticalScrollBar()->setValue(test.view()->verticalScrollBar()->maximum());
            return test.list().rowCount() == 250;
        }));
        const QStringList shown = test.titles();
        CHECK(QSet<QString>(shown.begin(), shown.end()).size() == 250);
        CHECK(isShown(test, "readFailed"));
    }
    SECTION("an entry that is chosen now is copied and deleted")
    {
        fail(StoreError::Busy);
        test.press(Qt::Key_Down);
        REQUIRE(eventually([&] { return test.child("previewText")->isVisible() && test.window->isPreviewUpToDate(); }));
        CHECK(isShown(test, "readFailed")); // the list has still not been read
        test.press(Qt::Key_Return);
        CHECK(eventually([&] { return pasted() == u"entry 248"; }));
        test.press(Qt::Key_Delete);
        CHECK_FALSE(test.titles().contains("entry 248"));
    }
    SECTION("Enter without a choice searches again")
    {
        fail(StoreError::Busy);
        test.press(Qt::Key_Delete);
        CHECK(test.titles().contains("entry 249"));
        test.press(Qt::Key_Return);
        CHECK(eventually([&] { return pasted() == u"entry 241"; }));
        CHECK_FALSE(isShown(test, "readFailed"));
    }
    SECTION("what is readable of a damaged history is copied at once")
    {
        fail(StoreError::Damaged);
        test.press(Qt::Key_Return);
        CHECK(eventually([&] { return pasted() == u"entry 249"; }));
    }
    SECTION("a preview that fails and works again does not hide it")
    {
        fail(StoreError::Busy);
        test.service->failNext(StoreError::Busy);
        test.press(Qt::Key_Down);
        QTest::qWait(200);
        test.press(Qt::Key_Down);
        REQUIRE(eventually([&] { return test.window->isPreviewUpToDate() && isShown(test, "previewText"); }));
        CHECK(isShown(test, "readFailed"));
        test.click("readFailedButton");
        REQUIRE(eventually([&] { return !isShown(test, "readFailed"); }));
        CHECK(test.titles().constFirst() == u"entry 241");
    }
}

TEST_CASE("Failed change is reported")
{
    WindowTest test;
    OtherProcess writer(test.file.path(), "BEGIN IMMEDIATE");
    prepare(test.file, [](HistoryStore& store) {
        for (const char* text : {"c", "b", "a"})
            REQUIRE(store.add(textCopy(text)));
    });
    writer.begin();
    test.open();
    test.select("b");
    const QStringList before = test.titles();
    test.press(Qt::Key_P, Qt::ControlModifier);
    REQUIRE(eventually([&] { return isShown(test, "changeFailed"); }));
    CHECK(test.label("changeFailed") == u"Не удалось закрепить: история занята другой программой");
    CHECK(test.titles() == before);
    CHECK(test.selected() == u"b");
    CHECK_FALSE(test.list().at(1).pinned);
    test.press(Qt::Key_Delete);
    REQUIRE(eventually([&] { return test.label("changeFailed") == u"Не удалось удалить: история занята другой программой"; }));
    CHECK(test.titles() == before);
    CHECK(test.selected() == u"b");
    CHECK_FALSE(isShown(test, "undoOffer"));
    writer.finish();

    // An undo that fails is offered again.
    test.press(Qt::Key_Delete);
    REQUIRE(eventually([&] { return isShown(test, "undoOffer"); }));
    CHECK_FALSE(isShown(test, "changeFailed"));
    test.service->failNext(StoreError::Busy);
    test.press(Qt::Key_Z, Qt::ControlModifier);
    REQUIRE(eventually([&] { return isShown(test, "changeFailed"); }));
    CHECK(test.label("changeFailed") == u"Не удалось вернуть: история занята другой программой");
    CHECK(isShown(test, "undoOffer"));
    test.press(Qt::Key_Z, Qt::ControlModifier);
    CHECK(eventually([&] { return test.titles() == before; }));
}

TEST_CASE("Failed search is not an empty result")
{
    WindowTest test;
    test.timings.searchingNoticeMs = 20;
    prepare(test.file, [](HistoryStore& store) {
        REQUIRE(store.add(textCopy("a")));
        REQUIRE(store.add(textCopy("b")));
    });
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    {
        const Occupied store(*test.service);
        test.type("a");
        test.press(Qt::Key_Return); // must not copy anything later
        test.press(Qt::Key_Escape);
        test.service->failNext(StoreError::Busy);
        test.type("a");
        QTest::qWait(test.timings.searchDelayMs + 50);
        CHECK(test.label("count") == u"Ищем…");
    }
    REQUIRE(eventually([&] { return isShown(test, "readFailed"); }));
    CHECK(test.label("readFailed") == u"Не удалось прочитать историю: история занята другой программой.");
    QTest::qWait(100);
    CHECK(test.label("count") == u"");
    CHECK_FALSE(isShown(test, "message"));
    CHECK(test.titles() == QStringList{"b", "a"});
    test.click("readFailedButton");
    REQUIRE(test.settled());
    CHECK(test.titles() == QStringList{"a"});
    CHECK_FALSE(isShown(test, "readFailed"));
    CHECK(eventually([&] { return test.label("count") == u"Найдено 1 из 2"; }));
}

TEST_CASE("Entry that cannot be read for the preview")
{
    WindowTest test;
    prepare(test.file, [](HistoryStore& store) {
        REQUIRE(store.add(textCopy("https://example.com")));
        REQUIRE(store.add(textCopy("b")));
    });
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    test.service->failNext(StoreError::Busy);
    test.press(Qt::Key_Down);
    REQUIRE(eventually([&] { return isShown(test, "readFailed"); }));
    CHECK(test.label("previewTitle") == u"Ссылка"); // never that of the entry before
    CHECK_FALSE(isShown(test, "previewText"));
    test.click("readFailedButton");
    CHECK(eventually([&] { return isShown(test, "previewText") && !isShown(test, "readFailed"); }));
    CHECK(test.child<QTextEdit>("previewText")->toPlainText() == u"https://example.com");
}
