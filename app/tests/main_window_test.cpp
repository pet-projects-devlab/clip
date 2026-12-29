#include "file_fixture.hpp"
#include "helpers.hpp"
#include "played_gnome.hpp"
#include "played_paste.hpp"
#include "recording_window_fixture.hpp"

#include <QClipboard>
#include <QScrollBar>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

// The window with some entries and a program that was used before it.
struct PastingWindow {
    PlayedNotifications notifications;
    PlayedPaste played;
    WindowTest test;

    explicit PastingWindow(Language language = Language::Russian)
    {
        prepare(test.file, [](HistoryStore& store) {
            for (const char* text : {"gamma", "beta", "alpha"})
                REQUIRE(store.add(textCopy(text)));
        });
        test.language = language;
        played.desktop.before = PlayedPasteDesktop::target();
        test.open();
        test.window->attach(played.desktop, played.paste);
        REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
        QApplication::clipboard()->setText("untouched");
    }
    QStringList told() const
    {
        QStringList result;
        for (const PlayedNotifications::Told& one : notifications.told)
            result << one.title;
        return result;
    }
    bool isOpen() const { return test.window->isVisible(); }
    [[nodiscard]] bool saysCopied()
    {
        return eventually([&] { return test.child("copied")->isVisible() && test.label("copied") == u"Скопировано"; });
    }
};

const QString pressCtrlV = QStringLiteral("Скопировано. Нажмите Ctrl+V");

} // namespace

TEST_CASE("Search narrows the list")
{
    WindowTest test;
    prepare(test.file, [](HistoryStore& store) {
        for (int i = 0; i < 40; ++i) {
            const bool matches = i % 6 == 0; // 7 of 40
            const qint64 id = valueOf(store.add(textCopy((matches ? QString("Договор %1") : QString("Счёт %1")).arg(i), 1'000 + i)));
            if (i == 0)
                REQUIRE(store.setPinned(id, true));
        }
    });
    test.open();
    CHECK(test.label("count") == u"40 записей");
    CHECK(test.selected() == u"Счёт 39");
    test.type("договор");
    CHECK_FALSE(test.window->isUpToDate());
    REQUIRE(test.settled());
    CHECK(test.titles() == QStringList{"Договор 0", "Договор 36", "Договор 30", "Договор 24", "Договор 18", "Договор 12", "Договор 6"});
    CHECK(test.list().index(0).data(EntryList::HeadingRole).toString() == u"Закреплённые");
    CHECK(test.list().index(1).data(EntryList::HeadingRole).toString() == u"1 января 1970");
    CHECK(test.selected() == u"Договор 36");
    CHECK(test.list().words() == u"договор");
    CHECK(eventually([&] { return test.label("count") == u"Найдено 7 из 40"; }));
    CHECK(test.label("status").startsWith(u"40 записей, "));

    // The first pinned one if there is no other.
    test.type(" 0");
    REQUIRE(eventually([&] { return test.label("count") == u"Найдено 2 из 40"; }));
    test.searchFor("0 договор");
    CHECK(test.titles() == QStringList{"Договор 0", "Договор 30"});
}

TEST_CASE("Fresh start on opening")
{
    const int pinned = GENERATE(2, 120);
    WindowTest test;
    prepare(test.file, [&](HistoryStore& store) {
        for (int i = 1; i <= 150; ++i) {
            const qint64 id = valueOf(store.add(textCopy(QString::number(i))));
            if (i <= pinned)
                REQUIRE(store.setPinned(id, true));
        }
    });
    test.open();
    CHECK(test.selected() == u"150");
    test.click("chipPinned");
    test.type("2");
    REQUIRE(test.settled());
    REQUIRE(test.list().rowCount() < 150);
    test.view()->setFocus();
    test.window->close();
    CHECK_FALSE(test.window->isVisible());

    test.window->showFresh();
    REQUIRE(QTest::qWaitForWindowActive(test.window.get()));
    REQUIRE(test.settled());
    CHECK(test.search()->text().isEmpty());
    CHECK_FALSE(test.child<QPushButton>("chipPinned")->isChecked());
    CHECK(test.child<QPushButton>("chipAll")->isChecked());
    CHECK(eventually([&] { return test.label("count") == u"150 записей"; }));
    CHECK(test.list().rowCount() >= 100);
    CHECK(test.selected() == u"150");
    CHECK(eventually([&] { return test.view()->viewport()->rect().contains(test.view()->visualRect(test.view()->currentIndex())); }));
    CHECK(test.search()->hasFocus());

    SECTION("a window that is already open keeps its search")
    {
        test.searchFor("15");
        test.window->showFresh();
        CHECK(test.search()->text() == u"15");
    }
    SECTION("a maximised window that was minimised is maximised again")
    {
        test.window->setWindowState(Qt::WindowMaximized | Qt::WindowMinimized);
        test.window->showFresh();
        CHECK(test.window->windowState().testFlag(Qt::WindowMaximized));
        CHECK_FALSE(test.window->isMinimized());
    }
}

TEST_CASE("Esc clears search and filters")
{
    WindowTest test;
    prepare(test.file, [](HistoryStore& store) {
        for (const char* text : {"a", "b", "c"})
            REQUIRE(store.add(textCopy(text)));
    });
    test.open();
    test.click("chipText");
    test.click("chipPinned");
    test.type("a");
    REQUIRE(test.settled());
    CHECK(test.label("message") == u"Ничего не найдено");
    test.press(Qt::Key_Escape);
    CHECK(test.search()->text().isEmpty());
    REQUIRE(test.settled());
    CHECK(test.child<QPushButton>("chipAll")->isChecked());
    CHECK_FALSE(test.child<QPushButton>("chipPinned")->isChecked());
    CHECK(test.titles() == QStringList{"c", "b", "a"});
    test.select("a");
    test.press(Qt::Key_Escape);
    CHECK(test.window->isUpToDate());
    CHECK(test.window->isVisible());
    CHECK(test.selected() == u"a");
}

TEST_CASE("Result of an earlier input is not shown")
{
    WindowTest test;
    test.timings.searchDelayMs = 400;
    prepare(test.file, [](HistoryStore& store) {
        for (const char* text : {"a", "b"})
            REQUIRE(store.add(textCopy(text)));
    });
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    Occupied store(*test.service);
    test.type("z");
    QTest::qWait(500); // now it waits for the store
    test.press(Qt::Key_Backspace);
    test.type("a");
    store.release();
    REQUIRE(eventually([&] {
        CHECK(test.list().rowCount() > 0);
        return test.window->isUpToDate();
    }));
    CHECK(test.titles() == QStringList{"a"});
}

TEST_CASE("Scrolling while a search runs")
{
    WindowTest test;
    prepare(test.file, [](HistoryStore& store) {
        for (int i = 0; i < 300; ++i)
            REQUIRE(store.add(textCopy(QString(i % 5 == 0 ? "found %1" : "other %1").arg(i))));
    });
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    {
        const Occupied store(*test.service);
        test.type("found");
        QTest::qWait(test.timings.searchDelayMs + 50);
        test.view()->verticalScrollBar()->setValue(test.view()->verticalScrollBar()->maximum());
        QTest::qWait(50);
    }
    REQUIRE(test.settled());
    QTest::qWait(200);
    const QStringList shown = test.titles();
    CHECK(shown.size() == 60);
    CHECK(QSet<QString>(shown.begin(), shown.end()).size() == shown.size());
}

TEST_CASE("Empty history")
{
    WindowTest test;
    test.open();
    CHECK(test.child("message")->isVisible());
    CHECK(test.label("message") == u"История пуста");
    CHECK_FALSE(test.child("messageButton")->isVisible());
    CHECK_FALSE(test.view()->isVisible());
    CHECK(eventually([&] { return test.label("count") == u"0 записей"; }));
}

TEST_CASE("Nothing found")
{
    WindowTest test;
    prepare(test.file, [](HistoryStore& store) {
        for (const char* text : {"a", "b"})
            REQUIRE(store.add(textCopy(text)));
    });
    test.open();
    test.searchFor("zzz");
    CHECK(test.child("message")->isVisible());
    CHECK(test.label("message") == u"Ничего не найдено");
    CHECK(eventually([&] { return test.label("count") == u"Найдено 0 из 2"; }));
    test.click("messageButton");
    REQUIRE(test.settled());
    CHECK_FALSE(test.child("message")->isVisible());
    CHECK(test.view()->isVisible());
    CHECK(test.titles() == QStringList{"b", "a"});
    CHECK(test.search()->hasFocus());
}

TEST_CASE("Window answers while the store is busy")
{
    WindowTest test;
    prepare(test.file, [](HistoryStore& store) {
        for (int i = 0; i < 60; ++i)
            REQUIRE(store.add(textCopy(QString("договор %1").arg(i))));
        REQUIRE(store.add(textCopy("счёт 5")));
    });
    test.open();
    QTest::qWait(200);
    test.service->occupy([](HistoryStore*) { std::this_thread::sleep_for(std::chrono::seconds(3)); });
    QElapsedTimer busy;
    busy.start();
    PauseMeter meter;
    QTest::qWait(20);
    const auto within = [&](const std::function<void()>& input, const std::function<bool()>& reacted) {
        QElapsedTimer clock;
        clock.start();
        input();
        CHECK(QTest::qWaitFor(reacted, 100));
        CHECK(clock.elapsed() <= 100);
    };
    QString typed;
    for (const QChar letter : QString("договор 5")) {
        typed += letter;
        within([&] { test.type(letter); }, [&] { return test.search()->text() == typed; });
        QTest::qWait(60);
    }
    const QString before = test.selected();
    within([&] { test.press(Qt::Key_Down); }, [&] { return test.selected() != before; });
    within([&] { test.click("chipText"); }, [&] { return test.child<QPushButton>("chipText")->isChecked(); });
    CHECK(eventually([&] { return test.label("count") == u"Ищем…"; }, 1'000));
    CHECK(busy.elapsed() < 2'900);
    CHECK(meter.longestMs() <= 100);
    REQUIRE(test.settled());
    CHECK(busy.elapsed() >= 2'900);
    CHECK(test.list().rowCount() == 15); // 5, 15, 25, 35, 45, 50 to 59
    CHECK(eventually([&] { return test.label("count") == u"Найдено 15 из 61"; }));
}

TEST_CASE("Nothing is cut off with a large font in a small window")
{
    const int textSize = GENERATE(11, 15, 20);
    const QFont before = QApplication::font();
    const auto restore = qScopeGuard([&] { QApplication::setFont(before); });
    QFont font = before;
    font.setPixelSize(textSize);
    QApplication::setFont(font);
    RecordingWindow test;
    enum { Text, Picture, File, SeveralFiles };
    const int kind = GENERATE(+Text, +Picture, +File, +SeveralFiles);
    // The longest thing that can be said of a file.
    test.outside.lookUp = [](const QByteArray&) { return FileFacts{FileFacts::Found::Yes, false, 123'456'789, 1'800'000'000'000}; };
    prepare(test.file, [&](HistoryStore& store) {
        NewEntry picture = pictureCopy("not a picture", {30'000, 20'000});
        picture.program = Program{"long", "Очень длинное название программы для обработки фотографий"};
        const FileDetails file{"file:///home/u/" + QByteArray("Очень длинное имя папки и файла ").repeated(8).toPercentEncoding() + "/a.docx", false, 1'000, 1'000};
        const NewEntry copies[] = {formattedCopy("договор", "<b>договор</b>"), picture, fileCopy({file}), fileCopy({file, file, file})};
        REQUIRE(store.add(copies[kind]));
    });
    test.open();
    test.window->resize(test.window->minimumSize());
    QTest::qWait(300);

    // Every text and button has the space it asks for, and controls of one parent do not overlap.
    QList<QWidget*> controls;
    for (QWidget* widget : test.window->findChildren<QWidget*>()) {
        const auto* label = qobject_cast<QLabel*>(widget);
        if (widget->isVisible() && ((label && !label->text().isEmpty()) || qobject_cast<QAbstractButton*>(widget)))
            controls << widget;
    }
    // What scrolls cannot be cut off.
    controls.removeIf([&](QWidget* widget) { return test.child("fileView")->isAncestorOf(widget); });
    CHECK(controls.size() > 12);
    for (const QWidget* control : controls) {
        INFO(control->objectName().toStdString() << " " << control->metaObject()->className());
        const auto* label = qobject_cast<const QLabel*>(control);
        if (!label || label->wordWrap() || label->sizePolicy().horizontalPolicy() != QSizePolicy::Ignored) // else it is shortened
            CHECK(control->width() >= control->minimumSizeHint().width());
        CHECK(control->height() >= control->minimumSizeHint().height());
        const QRect area(control->mapTo(test.window.get(), QPoint()), control->size());
        CHECK(test.window->rect().contains(area));
        for (const QWidget* other : controls) {
            INFO("and " << other->objectName().toStdString());
            if (other != control && !other->isAncestorOf(control) && !control->isAncestorOf(other))
                CHECK_FALSE(area.intersects(QRect(other->mapTo(test.window.get(), QPoint()), other->size())));
        }
    }
}

TEST_CASE("Enter without a target copies")
{
    PastingWindow one;
    WindowTest& test = one.test;
    SECTION("Enter, and nothing was used before")
    {
        one.played.desktop.before.reset();
        test.press(Qt::Key_Return);
    }
    SECTION("Enter, and the program has only a command of its own")
    {
        one.played.desktop.before->canPaste = false;
        test.press(Qt::Key_Return);
    }
    SECTION("Ctrl+C") { test.press(Qt::Key_C, Qt::ControlModifier); }
    SECTION("the button") { test.click("copy"); }
    CHECK(one.saysCopied());
    CHECK(QApplication::clipboard()->text() == u"alpha");
    QTest::qWait(400);
    CHECK(one.isOpen());
    CHECK(one.played.desktop.sent.isEmpty());
    CHECK(one.told().isEmpty());
}

TEST_CASE("Hint for Enter in the main window")
{
    PastingWindow one(GENERATE(Language::Russian, Language::English));
    WindowTest& test = one.test;
    const bool isRussian = test.language == Language::Russian;
    const auto change = [&](const std::optional<Target>& before, PasteDesktop::Access access = PasteDesktop::Access::Ready) {
        one.played.desktop.before = before;
        one.played.desktop.where = access;
        one.played.desktop.tellChange();
        return test.label("enterHint");
    };
    const QString copies = isRussian ? "копировать" : "copy";
    const auto keysOnButtons = [&] { return QStringList{test.child<Button>("copy")->key(), test.child<Button>("copyPlain")->key()}; };
    CHECK(keysOnButtons() == QStringList{"Ctrl+C", ""}); // they only copy
    CHECK(test.label("enterHint") == (isRussian ? u"вставить в «Редактор»" : u"paste into “Редактор”"));
    test.window->grab().save(isRussian ? "main-hint-ru.png" : "main-hint-en.png");
    CHECK(change(std::nullopt) == copies);
    CHECK(keysOnButtons() == QStringList{"Enter", "Shift+Enter"});
    CHECK(change(PlayedPasteDesktop::target("Почта")) == (isRussian ? u"вставить в «Почта»" : u"paste into “Почта”"));
    CHECK(change(PlayedPasteDesktop::target("")) == (isRussian ? u"вставить" : u"paste")); // nobody knows its name
    CHECK(change(PlayedPasteDesktop::target(), PasteDesktop::Access::Refused) == copies);
    // As long as a name can be, with signs that could mean something.
    const QString name = "A&B <b>длинное</b> имя програ…";
    CHECK(change(PlayedPasteDesktop::target(name)) == (isRussian ? "вставить в «" + name + "»" : "paste into “" + name + "”"));
    CHECK(test.child<QLabel>("enterHint")->textFormat() == Qt::PlainText);
    // It stays when there is little room, and is not cut off.
    test.window->resize(test.window->minimumSize());
    QTest::qWait(100);
    const auto* hint = test.child<QLabel>("enterHint");
    CHECK(hint->isVisible());
    CHECK(hint->width() >= hint->sizeHint().width());
    CHECK(test.window->rect().contains(QRect(hint->mapTo(test.window.get(), QPoint()), hint->size())));
    test.window->grab().save(isRussian ? "main-hint-narrow-ru.png" : "main-hint-narrow-en.png");
    test.window->setChoosing({.isPlain = true}); // the longest words of all
    QTest::qWait(100);
    CHECK(hint->text().endsWith(isRussian ? "без оформления" : "without formatting"));
    CHECK(hint->isVisible());
    CHECK(hint->width() >= hint->sizeHint().width());
}

TEST_CASE("Paste from the main window at every step")
{
    PastingWindow one;
    WindowTest& test = one.test;
    SECTION("nothing asks for the entry, and then something does")
    {
        test.press(Qt::Key_Return);
        CHECK(eventually([&] { return one.told() == QStringList{pressCtrlV}; }));
        CHECK_FALSE(one.isOpen());
        CHECK(one.played.desktop.sent == QStringList{"Редактор"});
        CHECK(pasted().value("text/plain") == "alpha");
        CHECK(eventually([&] { return one.notifications.withdrawn == QList<uint>{1}; }));
    }
    SECTION("the program has gone before the keys")
    {
        one.played.desktop.result = Sent::Result::NotSent;
        test.press(Qt::Key_Return);
        CHECK(eventually([&] { return one.told() == QStringList{pressCtrlV}; }));
        CHECK_FALSE(one.isOpen());
    }
    SECTION("a key is held too long")
    {
        one.played.desktop.areKeysUp = false;
        test.press(Qt::Key_Return);
        CHECK(eventually([&] { return one.told() == QStringList{pressCtrlV}; }));
        CHECK_FALSE(one.isOpen());
        CHECK(one.played.desktop.sent.isEmpty());
    }
    SECTION("the release of a key never comes")
    {
        QTest::keyPress(test.window->windowHandle(), Qt::Key_Return);
        CHECK(eventually([&] { return one.played.desktop.sent.isEmpty() && one.told() == QStringList{pressCtrlV}; }, 6000));
        CHECK_FALSE(one.isOpen());
    }
    SECTION("a key repeats until it is released")
    {
        QTest::keyPress(test.window->windowHandle(), Qt::Key_Return);
        for (int i = 0; i < 9; ++i) {
            QTest::qWait(500);
            QKeyEvent repeated(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, "\r", true);
            QApplication::sendEvent(test.window->windowHandle(), &repeated);
        }
        CHECK(one.isOpen());
        QTest::keyRelease(test.window->windowHandle(), Qt::Key_Return);
        CHECK(eventually([&] { return !one.isOpen(); }));
    }
    SECTION("keys until the window closes")
    {
        Occupied store(*test.service);
        test.press(Qt::Key_Return);
        test.press(Qt::Key_Delete);
        test.press(Qt::Key_Down);
        CHECK(test.selected() == u"alpha");
        CHECK(test.titles().size() == 3);
        store.release();
        CHECK(eventually([&] { return one.played.desktop.sent.size() == 1; }));
        CHECK(QApplication::clipboard()->text() == u"alpha");
    }
    SECTION("the user closes the window")
    {
        Occupied store(*test.service);
        test.press(Qt::Key_Return);
        test.window->close();
        store.release();
        QTest::qWait(500);
        CHECK(one.played.desktop.sent.isEmpty());
    }
    SECTION("before the result of a search")
    {
        Occupied store(*test.service);
        test.type("beta");
        test.press(Qt::Key_Return);
        store.release();
        CHECK(eventually([&] { return one.played.desktop.sent.size() == 1; }));
        CHECK(QApplication::clipboard()->text() == u"beta");
        CHECK_FALSE(one.isOpen());
    }
    // Afterwards everything works again.
    one.played.desktop.areKeysUp = true;
    one.played.desktop.result = Sent::Result::Done;
    one.played.desktop.sent.clear();
    test.window->showFresh();
    REQUIRE(QTest::qWaitForWindowActive(test.window.get()));
    REQUIRE(test.settled());
    test.press(Qt::Key_Return, Qt::ShiftModifier);
    CHECK(eventually([&] { return one.played.desktop.sent.size() == 1; }));
    CHECK_FALSE(one.isOpen());
}

TEST_CASE("Another window during the choice in the main window")
{
    PastingWindow one;
    WindowTest& test = one.test;
    QWidget other;
    const auto takeKeyboard = [&] {
        other.show();
        other.activateWindow();
        REQUIRE(QTest::qWaitForWindowActive(&other));
    };
    QString expected = "alpha";
    SECTION("while the entry is read")
    {
        Occupied store(*test.service);
        test.press(Qt::Key_Return);
        takeKeyboard();
        store.release();
        CHECK(one.saysCopied());
    }
    SECTION("while a key is held")
    {
        one.played.desktop.areKeysUp = false;
        test.press(Qt::Key_Return);
        REQUIRE(eventually([&] { return QApplication::clipboard()->text() == u"alpha"; }));
        takeKeyboard();
        CHECK(one.saysCopied());
        one.played.desktop.areKeysUp = true;
    }
    SECTION("while the list is on its way")
    {
        expected = "beta";
        Occupied store(*test.service);
        test.type("beta");
        test.press(Qt::Key_Return);
        takeKeyboard();
        store.release();
        CHECK(one.saysCopied());
    }
    QTest::qWait(500);
    CHECK(QApplication::clipboard()->text() == expected);
    CHECK(one.isOpen());
    CHECK(other.isActiveWindow());
    CHECK(one.played.desktop.sent.isEmpty());
    CHECK(one.played.desktop.activated == 0);
    CHECK(one.told().isEmpty());
}

TEST_CASE("Entry that cannot be copied keeps the window open")
{
    PastingWindow one;
    WindowTest& test = one.test;
    std::atomic<bool> gone = false;
    const qint64 id = test.list().at(0).id;
    test.service->occupy([&](HistoryStore* store) { gone = store->remove({id}).ok(); });
    REQUIRE(eventually([&] { return gone.load(); }));
    test.press(Qt::Key_Return);
    CHECK(eventually([&] { return test.child("changeFailed")->isVisible(); }));
    CHECK(test.label("changeFailed") == u"Не удалось скопировать: записи больше нет");
    QTest::qWait(500);
    CHECK(one.isOpen());
    CHECK(QApplication::clipboard()->text() == u"untouched");
    CHECK(one.played.desktop.sent.isEmpty());
    CHECK(one.told().isEmpty());
}

TEST_CASE("Pasting makes a deletion final")
{
    PastingWindow one;
    WindowTest& test = one.test;
    test.press(Qt::Key_Delete);
    REQUIRE(eventually([&] { return test.child("undoOffer")->isVisible(); }));
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate() && test.selected() == u"beta"; }));
    test.press(Qt::Key_Return);
    REQUIRE(eventually([&] { return one.played.desktop.sent.size() == 1; }));
    CHECK_FALSE(one.isOpen());
    CHECK(eventually([&] { return !test.file.allBytes().contains("alpha"); }));
    test.window->showFresh();
    REQUIRE(test.settled());
    CHECK_FALSE(test.child("undoOffer")->isVisible());
    CHECK(test.titles() == QStringList{"beta", "gamma"});
}

TEST_CASE("Paste of the main window is taken over")
{
    PastingWindow one;
    WindowTest& test = one.test;
    one.played.desktop.areKeysUp = false;
    test.press(Qt::Key_Return);
    REQUIRE(eventually([&] { return QApplication::clipboard()->text() == u"alpha"; }));
    one.played.paste.takeOver(); // by the function for pasting without formatting
    CHECK(one.saysCopied());
    CHECK(one.isOpen());
    one.played.desktop.areKeysUp = true;
    test.press(Qt::Key_Down); // the window takes keys as before
    CHECK(eventually([&] { return test.selected() == u"beta"; }));
    test.press(Qt::Key_Return);
    CHECK(eventually([&] { return one.played.desktop.sent.size() == 1; }));
    CHECK(QApplication::clipboard()->text() == u"beta");
    CHECK_FALSE(one.isOpen());
}

TEST_CASE("Choice keeps what it was made with")
{
    PastingWindow one;
    WindowTest& test = one.test;
    const auto addFormatted = [&](const char* text) {
        std::atomic<bool> isAdded = false;
        test.service->occupy([&](HistoryStore* store) {
            isAdded = store->add(formattedCopy(QString::fromLatin1(text), "<b>" + QByteArray(text) + "</b>", 5'000'000'000'000)).ok();
        });
        REQUIRE(eventually([&] { return isAdded.load(); }));
    };
    addFormatted("delta");
    test.searchFor("delta");
    test.window->setChoosing({.pastes = true, .isPlain = true});
    bool isPlain = true;
    SECTION("changed while the entry is read")
    {
        Occupied store(*test.service);
        test.press(Qt::Key_Return);
        test.window->setChoosing({.pastes = false, .isPlain = false});
        store.release();
    }
    SECTION("changed while the list is on its way")
    {
        Occupied store(*test.service);
        test.search()->clear();
        test.type("delt");
        test.press(Qt::Key_Return);
        test.window->setChoosing({.pastes = false, .isPlain = false});
        store.release();
    }
    SECTION("the other way round")
    {
        Occupied store(*test.service);
        test.search()->clear();
        test.type("delt");
        test.press(Qt::Key_Return, Qt::ShiftModifier);
        test.window->setChoosing({.pastes = false, .isPlain = true});
        store.release();
        isPlain = false;
    }
    CHECK(eventually([&] { return one.played.desktop.sent.size() == 1; }));
    const auto found = pasted();
    CHECK(found.value("text/plain") == "delta");
    CHECK(found.contains("text/html") == !isPlain);
}
