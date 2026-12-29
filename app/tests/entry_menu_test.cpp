#include "entry_menu.hpp"
#include "file_fixture.hpp"
#include "helpers.hpp"
#include "picture_view.hpp"
#include "pictures.hpp"
#include "played_opening.hpp"
#include "played_paste.hpp"
#include "recording_window_fixture.hpp"

#include <QClipboard>
#include <QContextMenuEvent>
#include <QMenu>
#include <QSplitter>

#include <thread>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

PreviewPane* previewOf(const WindowTest& test) { return test.window->findChild<PreviewPane*>(); }

[[nodiscard]] bool isRead(const WindowTest& test)
{
    return eventually([&] { return test.window->isPreviewUpToDate(); });
}

QMenu* openedMenu()
{
    auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
    return menu && menu->objectName() == u"entryMenu" ? menu : nullptr;
}

enum class By { Mouse, MenuKey, ShiftF10 };

// Asks for the menu of the selected entry, or with the mouse for that of this row.
void askForMenu(const WindowTest& test, By by, int row = 0)
{
    if (by == By::ShiftF10) {
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_F10, Qt::ShiftModifier);
        return;
    }
    const bool isMouse = by == By::Mouse;
    QWidget* target = isMouse ? test.view()->viewport() : QApplication::focusWidget();
    const QPoint place = isMouse ? test.view()->visualRect(test.list().index(row)).center() : target->rect().center();
    QContextMenuEvent event(isMouse ? QContextMenuEvent::Mouse : QContextMenuEvent::Keyboard, place, target->mapToGlobal(place));
    QApplication::sendEvent(target, &event);
}

QMenu* menuFor(const WindowTest& test, By by, int row = 0)
{
    askForMenu(test, by, row);
    REQUIRE(eventually([] { return openedMenu(); }));
    return openedMenu();
}

QStringList textsOf(const QMenu* menu)
{
    QStringList texts;
    for (const QAction* line : menu->actions()) {
        if (!line->isSeparator())
            texts << line->text();
    }
    return texts;
}

void leave(QMenu* menu)
{
    menu->close();
    REQUIRE(eventually([] { return !QApplication::activePopupWidget(); }));
}

void take(QMenu* menu, const char* name)
{
    auto* line = menu->findChild<QAction*>(QString::fromLatin1(name));
    if (!line)
        FAIL("the menu has no line " << name);
    menu->setActiveAction(line);
    QTest::keyClick(menu, Qt::Key_Return);
    REQUIRE(eventually([] { return !QApplication::activePopupWidget(); }));
}

void choose(WindowTest& test, int row)
{
    test.view()->setCurrentIndex(test.list().index(row));
    REQUIRE(isRead(test));
}

} // namespace

TEST_CASE("Preview is switched off")
{
    std::atomic<int> decoded = 0;
    WindowTest test;
    test.outside.decode = [&](QImageReader& reader) {
        ++decoded;
        return decodePicture(reader);
    };
    prepare(test.file, [](HistoryStore& store) {
        for (int i = 0; i < 11; ++i) // the newest is a picture
            REQUIRE(store.add(i % 2 == 0 ? pictureCopy(pngOf({100 + i, 20}), {100 + i, 20}) : textCopy("text " + QByteArray::number(i))));
    });
    // All rows are in view, so their pictures are there before.
    Appearance chosen{.density = Density::Compact, .hasRowDetails = false};
    test.scheme.choose(chosen);
    test.open();
    REQUIRE(test.view()->rowsInView().size() == 11);
    REQUIRE(eventually([&] { return test.child<PictureView>("picture")->hasPicture() && decoded == 7; }));
    REQUIRE(isRead(test));

    chosen.hasPreview = false;
    test.scheme.choose(chosen);
    CHECK_FALSE(previewOf(test)->isVisible());
    CHECK_FALSE(test.child<PictureView>("picture")->hasPicture());
    CHECK(eventually([&] { return test.view()->width() == test.window->findChild<QSplitter*>()->width(); }));

    // The next question to the store fails. It is still waiting when all have been selected, so there was none.
    test.service->failNext(StoreError::Failed);
    for (int i = 0; i < 10; ++i) {
        test.press(Qt::Key_Down);
        REQUIRE(isRead(test));
    }
    CHECK(decoded == 7);
    test.press(Qt::Key_C, Qt::ControlModifier);
    CHECK(eventually([&] { return test.child("changeFailed")->isVisible(); }));

    test.press(Qt::Key_Up);
    REQUIRE(isRead(test));
    test.press(Qt::Key_C, Qt::ControlModifier);
    CHECK(eventually([] { return QApplication::clipboard()->text() == u"text 1"; }));
    test.press(Qt::Key_P, Qt::ControlModifier);
    CHECK(eventually([&] { return test.list().at(0).pinned && test.list().at(0).title == u"text 1"; }));
    test.press(Qt::Key_Delete);
    CHECK(eventually([&] { return test.child("undoOffer")->isVisible() && test.list().rowCount() == 10; }));
    test.press(Qt::Key_Z, Qt::ControlModifier);
    CHECK(eventually([&] { return test.list().rowCount() == 11 && test.selected() == u"text 1"; }));
    CHECK_FALSE(previewOf(test)->isVisible());

    chosen.hasPreview = true;
    test.scheme.choose(chosen);
    CHECK(previewOf(test)->isVisible());
    CHECK(eventually([&] { return test.child<QTextEdit>("previewText")->toPlainText() == u"text 1"; }));
}

TEST_CASE("Preview for a moment")
{
    WindowTest test;
    prepare(test.file, [](HistoryStore& store) {
        for (const char* text : {"c", "b", "a"})
            REQUIRE(store.add(textCopy(text)));
    });
    const Appearance chosen{.hasPreview = false};
    test.scheme.choose(chosen);
    test.open();
    const auto shows = [&](const QString& text) {
        return eventually([&] { return previewOf(test)->isVisible() && test.child<QTextEdit>("previewText")->toPlainText() == text; });
    };
    CHECK_FALSE(previewOf(test)->isVisible());
    test.press(Qt::Key_F9);
    CHECK(shows("a"));
    CHECK(previewOf(test)->width() >= previewOf(test)->minimumWidth());
    test.press(Qt::Key_Down);
    CHECK(shows("b"));
    test.window->close();
    test.window->showFresh();
    REQUIRE(test.settled());
    CHECK_FALSE(previewOf(test)->isVisible());
    test.press(Qt::Key_F9);
    CHECK(shows("a"));
    test.press(Qt::Key_F9);
    CHECK_FALSE(previewOf(test)->isVisible());
    CHECK(test.scheme.chosen() == chosen);

    // The line in the menu of the window does the same.
    test.click("menu");
    REQUIRE(eventually([] { return QApplication::activePopupWidget(); }));
    auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
    CHECK(menu->findChild<QAction*>("preview")->text() == u"Показать просмотр");
    take(menu, "preview");
    CHECK(shows("a"));
}

TEST_CASE("Hiding the preview that has the keyboard")
{
    const Files files;
    WindowTest test;
    prepare(test.file, [&](HistoryStore& store) {
        REQUIRE(store.add(fileCopy({files.made("a.txt"), files.made("b.txt")})));
        REQUIRE(store.add(textCopy("text")));
    });
    test.open();
    for (const auto& [row, name] : {std::pair(0, "previewText"), std::pair(0, "copy"), std::pair(1, "fileList")}) {
        INFO(name);
        choose(test, row);
        test.child(name)->setFocus();
        REQUIRE(test.child(name)->hasFocus());
        test.press(Qt::Key_F9);
        CHECK_FALSE(previewOf(test)->isVisible());
        CHECK(test.search()->hasFocus());
        test.press(Qt::Key_F9);
        CHECK(previewOf(test)->isVisible());
        CHECK(test.search()->hasFocus());
    }
}

TEST_CASE("Preview is hidden while a picture is on its way")
{
    WindowTest test;
    test.outside.decode = [](QImageReader& reader) {
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        return decodePicture(reader);
    };
    prepare(test.file, [](HistoryStore& store) {
        REQUIRE(store.add(textCopy("text")));
        REQUIRE(store.add(pictureCopy(pngOf({40, 30}), {40, 30})));
    });
    test.open();
    REQUIRE(isRead(test));
    const auto* picture = test.child<PictureView>("picture");
    REQUIRE_FALSE(picture->hasPicture());
    test.press(Qt::Key_F9);
    QTest::qWait(600);
    CHECK_FALSE(picture->hasPicture());
    test.press(Qt::Key_F9);
    CHECK(eventually([&] { return picture->hasPicture(); }));

    // Undone while it is hidden, and shown again.
    test.press(Qt::Key_Delete);
    REQUIRE(eventually([&] { return test.child("undoOffer")->isVisible(); }));
    test.press(Qt::Key_F9);
    test.press(Qt::Key_Z, Qt::ControlModifier);
    REQUIRE(eventually([&] { return test.list().rowCount() == 2; }));
    REQUIRE(isRead(test));
    CHECK_FALSE(picture->hasPicture());
    test.press(Qt::Key_F9);
    CHECK(eventually([&] { return picture->hasPicture(); }));
}

TEST_CASE("Menu by type of entry")
{
    const Files files;
    const QList<FileDetails> three{files.made("a.txt"), files.made("b.txt"), files.made("c.txt")};
    WindowTest test;
    prepare(test.file, [&](HistoryStore& store) {
        NewEntry onlyHtml;
        onlyHtml.formats = {{"text/html", "<b>only html</b>"}};
        onlyHtml.copiedAtMs = 1;
        REQUIRE(store.add(onlyHtml));
        REQUIRE(store.add(fileCopy(three)));
        REQUIRE(store.add(fileCopy({three[0]})));
        REQUIRE(store.add(pictureCopy(pngOf({30, 20}), {30, 20})));
        REQUIRE(store.add(formattedCopy("formatted", "<b>formatted</b>")));
        REQUIRE(store.add(textCopy("plain")));
    });
    SECTION("the lines")
    {
        const bool isRussian = GENERATE(true, false), isShown = GENERATE(true, false);
        INFO((isRussian ? "Russian" : "English") << (isShown ? ", preview shown" : ", preview hidden"));
        test.language = isRussian ? Language::Russian : Language::English;
        test.scheme.choose({.hasPreview = isShown});
        test.open();
        const auto in = [&](const char* russian, const char* english) { return QString::fromUtf8(isRussian ? russian : english); };
        const QString copy = in("Копировать\tEnter", "Copy\tEnter");
        const QStringList end{in("Закрепить\tCtrl+P", "Pin\tCtrl+P"), in("Удалить\tDel", "Delete\tDel"),
                              isShown ? in("Скрыть просмотр\tF9", "Hide preview\tF9") : in("Показать просмотр\tF9", "Show preview\tF9")};
        const QStringList opening{in("Открыть", "Open"), in("Показать в папке", "Show in folder")};
        const QStringList expected[] = {
            QStringList{copy} + end,
            QStringList{copy, in("Без оформления\tShift+Enter", "Without formatting\tShift+Enter")} + end,
            QStringList{copy, in("Сохранить как…", "Save as…")} + end,
            QStringList{copy, in("Копировать путь", "Copy path")} + opening + end,
            QStringList{copy, in("Копировать пути", "Copy paths")} + (isShown ? opening : QStringList{in("Выбрать файл…", "Choose a file…")}) + end,
            QStringList{copy} + end, // there is no text to copy alone
        };
        for (int row = 0; row < 6; ++row) {
            INFO(row);
            choose(test, (row + 1) % 6);
            QMenu* menu = menuFor(test, By::Mouse, row); // selects the row
            CHECK(test.view()->currentIndex().row() == row);
            CHECK(textsOf(menu) == expected[row]);
            leave(menu);
            for (const By by : {By::MenuKey, By::ShiftF10}) {
                for (QWidget* from : std::initializer_list<QWidget*>{test.search(), test.view()}) {
                    REQUIRE(isRead(test));
                    from->setFocus();
                    menu = menuFor(test, by);
                    CHECK(textsOf(menu) == expected[row]);
                    CHECK(menu->activeAction() == menu->actions().constFirst());
                    leave(menu);
                }
            }
        }
        test.press(Qt::Key_P, Qt::ControlModifier);
        REQUIRE(eventually([&] { return test.list().at(0).pinned; }));
        QMenu* menu = menuFor(test, By::Mouse);
        CHECK(textsOf(menu).contains(in("Открепить\tCtrl+P", "Unpin\tCtrl+P")));
        leave(menu);
    }
    SECTION("what they do while the preview is hidden")
    {
        const XdgOpen desktop;
        const FileManager manager;
        QString suffix;
        test.outside.chooseFile = [&](QWidget*, const QString&, const QString& wanted, const std::function<void(const QString&)>& done) {
            suffix = wanted;
            done(files.path("saved.png"));
        };
        test.scheme.choose({.hasPreview = false});
        test.open();
        REQUIRE(isRead(test));
        take(menuFor(test, By::Mouse, 1), "copy");
        CHECK(eventually([] { return pasted().value("text/html") == "<b>formatted</b>"; }));
        take(menuFor(test, By::Mouse, 1), "copyPlain");
        CHECK(eventually([] { const auto found = pasted(); return found.value("text/plain") == "formatted" && !found.contains("text/html"); }));
        take(menuFor(test, By::Mouse, 2), "savePicture");
        CHECK(eventually([&] { return test.child("saved")->isVisible(); }));
        CHECK(suffix == u"png");
        QFile saved(files.path("saved.png"));
        REQUIRE(saved.open(QIODevice::ReadOnly));
        CHECK(saved.readAll() == pngOf({30, 20}));
        take(menuFor(test, By::Mouse, 3), "copyPath");
        CHECK(eventually([&] { return pasted().value("text/plain") == QFile::encodeName(files.path("a.txt")); }));
        take(menuFor(test, By::Mouse, 3), "openFile");
        CHECK(eventually([&] { return desktop.opened() == QList<QByteArray>{QFile::encodeName(files.path("a.txt"))}; }));
        take(menuFor(test, By::Mouse, 3), "showFile");
        CHECK(eventually([&] { return manager.shown == QStringList{QString::fromLatin1(three[0].uri)}; }));
        take(menuFor(test, By::Mouse, 1), "pin");
        CHECK(eventually([&] { return test.list().at(0).pinned && test.list().at(0).title == u"formatted"; }));
        take(menuFor(test, By::Mouse, 1), "delete");
        CHECK(eventually([&] { return test.child("undoOffer")->isVisible(); }));
        CHECK_FALSE(test.titles().contains("plain"));
        CHECK_FALSE(previewOf(test)->isVisible());
        take(menuFor(test, By::Mouse, 0), "preview");
        CHECK(previewOf(test)->isVisible());
        CHECK_FALSE(test.child("changeFailed")->isVisible());
    }
    SECTION("the chosen one of several files while the preview is shown")
    {
        const XdgOpen desktop;
        test.open();
        choose(test, 4);
        test.child("fileList")->setFocus();
        test.press(Qt::Key_Down);
        take(menuFor(test, By::Mouse, 4), "openFile");
        CHECK(eventually([&] { return desktop.opened() == QList<QByteArray>{QFile::encodeName(files.path("b.txt"))}; }));
    }
}

TEST_CASE("Menu names the keys that do the same")
{
    PlayedPaste played;
    WindowTest test;
    prepare(test.file, [](HistoryStore& store) { REQUIRE(store.add(formattedCopy("text", "<b>text</b>"))); });
    played.desktop.before = PlayedPasteDesktop::target();
    test.open();
    REQUIRE(isRead(test));
    const auto firstTwo = [&] {
        QMenu* menu = menuFor(test, By::Mouse);
        const QStringList texts = textsOf(menu).first(2);
        leave(menu);
        return texts;
    };
    CHECK(firstTwo() == QStringList{"Копировать\tEnter", "Без оформления\tShift+Enter"});
    test.window->setChoosing({.pastes = true, .isPlain = true});
    CHECK(firstTwo() == QStringList{"Копировать\tCtrl+C", "Без оформления\tEnter"});
    test.window->attach(played.desktop, played.paste); // there is a program to paste into
    CHECK(firstTwo() == QStringList{"Копировать\tCtrl+C", "Без оформления"});
    test.window->setChoosing({.pastes = false, .isPlain = false});
    CHECK(firstTwo() == QStringList{"Копировать\tEnter", "Без оформления\tShift+Enter"});
}

TEST_CASE("No menu where nothing can be done")
{
    PlayedPaste played;
    WindowTest test;
    prepare(test.file, [](HistoryStore& store) { REQUIRE(store.add(textCopy("text"))); });
    test.open();
    REQUIRE(isRead(test));
    const auto opensNone = [&] {
        askForMenu(test, By::Mouse);
        askForMenu(test, By::MenuKey);
        askForMenu(test, By::ShiftF10);
        QTest::qWait(50);
        return !QApplication::activePopupWidget();
    };
    SECTION("the search is on its way")
    {
        Occupied store(*test.service);
        test.type("te");
        CHECK(opensNone());
        QTest::qWait(300);
        CHECK(opensNone());
        store.release();
        REQUIRE(test.settled());
        leave(menuFor(test, By::ShiftF10));
    }
    SECTION("the list is empty")
    {
        test.searchFor("nothing like it");
        CHECK(opensNone());
    }
    SECTION("a paste is being prepared")
    {
        played.desktop.before = PlayedPasteDesktop::target();
        played.desktop.areKeysUp = false;
        test.window->attach(played.desktop, played.paste);
        test.press(Qt::Key_Return);
        CHECK(opensNone());
        test.press(Qt::Key_F9);
        CHECK(previewOf(test)->isVisible());
        test.window->close();
    }
    SECTION("beside the rows")
    {
        QWidget* target = test.view()->viewport();
        const QPoint place(20, target->height() - 5);
        QContextMenuEvent event(QContextMenuEvent::Mouse, place, target->mapToGlobal(place));
        QApplication::sendEvent(target, &event);
        CHECK_FALSE(QApplication::activePopupWidget());
    }
    SECTION("one is open already")
    {
        const QMenu* menu = menuFor(test, By::ShiftF10);
        askForMenu(test, By::MenuKey);
        CHECK(openedMenu() == menu);
        test.window->close(); // takes it along
        CHECK(eventually([] { return !QApplication::activePopupWidget(); }));
    }
}

TEST_CASE("Choosing one of several files")
{
    const XdgOpen desktop;
    const Files files;
    WindowTest test;
    prepare(test.file, [&](HistoryStore& store) {
        REQUIRE(store.add(textCopy("text")));
        REQUIRE(store.add(fileCopy({files.made("a.txt"), files.made("b.txt"), files.made("c.txt")})));
    });
    test.scheme.choose({.hasPreview = false});
    test.open();
    REQUIRE(isRead(test));
    take(menuFor(test, By::ShiftF10), "chooseFile");
    CHECK(previewOf(test)->isVisible());
    REQUIRE(eventually([&] { return test.child("fileList")->hasFocus(); }));
    test.press(Qt::Key_Down);
    test.click("openFile");
    CHECK(eventually([&] { return desktop.opened() == QList<QByteArray>{QFile::encodeName(files.path("b.txt"))}; }));
}

TEST_CASE("Program is not started from the menu")
{
    const XdgOpen desktop;
    const Files files;
    const FileDetails script = files.made("run.sh", "#!/bin/sh\n");
    REQUIRE(QFile::setPermissions(files.path("run.sh"), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    WindowTest test;
    prepare(test.file, [&](HistoryStore& store) { REQUIRE(store.add(fileCopy({script}))); });
    test.scheme.choose({.hasPreview = false});
    test.open();
    REQUIRE(isRead(test));
    take(menuFor(test, By::Mouse), "openFile");
    CHECK(eventually([&] { return test.label("changeFailed").startsWith("Clip не запускает программы"); }));
    QTest::qWait(200);
    CHECK(desktop.opened().isEmpty());
}

TEST_CASE("Entry leaves while its menu is open")
{
    RecordingWindow test;
    qint64 goes = 0;
    prepare(test.file, [&](HistoryStore& store) {
        REQUIRE(store.add(textCopy("c")));
        goes = valueOf(store.add(textCopy("b")));
        REQUIRE(store.add(textCopy("a")));
    });
    test.open();
    test.connectRecorder();
    test.select("b");
    REQUIRE(isRead(test));
    QMenu* menu = menuFor(test, By::ShiftF10);
    SECTION("a limit deletes it")
    {
        test.service->occupy([&](HistoryStore* store) { REQUIRE(store->remove({goes})); });
        emit test.service->entriesHidden();
        REQUIRE(eventually([&] { return test.titles() == QStringList{"a", "c"} && test.window->isUpToDate(); }));
        take(menu, "delete");
        QTest::qWait(200);
        CHECK(test.titles() == QStringList{"a", "c"});
        CHECK_FALSE(test.child("undoOffer")->isVisible());
    }
    SECTION("a new copy moves the list")
    {
        test.copy("new");
        REQUIRE(eventually([&] { return test.titles() == QStringList{"new", "a", "b", "c"} && test.window->isUpToDate(); }));
        take(menu, "delete");
        CHECK(eventually([&] { return test.child("undoOffer")->isVisible(); }));
        CHECK(test.titles() == QStringList{"new", "a", "c"});
    }
}
