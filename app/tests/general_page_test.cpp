#include "general_page.hpp"

#include "extension_files.hpp"
#include "played_gnome.hpp"
#include "settings_fixture.hpp"

#include <QAccessible>
#include <QMenu>
#include <QScrollArea>
#include <QScrollBar>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

const HotkeyState noKeys;
const HotkeyState takenKeys{.works = {}, .isTaken = true, .owner = "Other"};

const QByteArray entry = "[Desktop Entry]\nType=Application\nName=Clip\nExec=/usr/bin/clip --background\n";

// The page in the settings.
class GeneralTest : public SettingsTest {
public:
    explicit GeneralTest(bool hasEntry = true)
    {
        if (hasEntry)
            write(systemFolder(), entry);
    }
    static QString in(const QString& folder) { return folder + "/org.clip.Clip.desktop"; }
    static void write(const QString& folder, const QByteArray& bytes)
    {
        REQUIRE(QDir().mkpath(folder));
        QFile file(in(folder));
        REQUIRE(file.open(QIODevice::WriteOnly));
        REQUIRE(file.write(bytes) == bytes.size());
    }

    void openPage()
    {
        if (!service)
            open();
        openSettings(SettingsPage::General);
    }
    void activate()
    {
        page->show();
        page->activateWindow();
        REQUIRE(QTest::qWaitForWindowActive(page.get()));
    }
    void turn(const char* name) { QTest::mouseClick(part<Switch>(name), Qt::LeftButton); }
    bool isOn(const char* name) const { return part<Switch>(name)->isChecked(); }
};

} // namespace

TEST_CASE("Ways without the icon are true")
{
    GeneralTest test;
    test.openPage();
    const QString inWindow = " Приостановить запись и завершить Clip можно в его окне.";
    const QString both = "Без значка Clip открывается сочетанием Ctrl+Alt+H и из меню приложений." + inWindow;
    const HotkeyState quick = test.hotkeys.quick, history = test.hotkeys.history;
    CHECK(test.said("trayWays") == both);
    // While the page is open one is given up, then the other is taken, then both work again.
    test.hotkeys.set(quick, noKeys);
    CHECK(test.said("trayWays") == "Без значка сочетание Ctrl+Alt+V открывает быструю вставку, а меню приложений — окно Clip." + inWindow);
    test.hotkeys.set(takenKeys, noKeys);
    CHECK(test.said("trayWays") == "Без значка Clip открывается из меню приложений." + inWindow);
    test.hotkeys.set(noKeys, history);
    CHECK(test.said("trayWays") == both);
    test.hotkeys.set(quick, {.works = QKeySequence("Meta+Shift+J")});
    CHECK(test.said("trayWays") == "Без значка Clip открывается сочетанием Win+Shift+J и из меню приложений." + inWindow);
    test.hotkeys.set(quick, history);

    test.turn("trayIcon");
    CHECK_FALSE(test.values->general().hasTray);
    CHECK(test.said("trayWays") == both);
    test.turn("trayIcon");
    CHECK(test.values->general().hasTray);
}

TEST_CASE("Icon on GNOME")
{
    GeneralTest test;
    test.isGnome = GENERATE(false, true);
    test.openPage();
    CHECK(test.said("trayWays").contains("В GNOME для значка нужно расширение AppIndicator. В Ubuntu оно уже есть.") == test.isGnome);
}

TEST_CASE("General page with the keyboard alone")
{
    GeneralTest test;
    test.openPage();
    const auto press = [](Qt::Key key) { QTest::keyClick(QApplication::focusWidget(), key); };
    const auto isOn = [&](const char* name) { return QAccessible::queryAccessibleInterface(test.part(name))->state().checked == 1; };
    CHECK(QApplication::focusWidget() == test.part("generalItem"));
    for (const char* item : {"generalItem", "historyItem", "hotkeysItem", "privacyItem", "appearanceItem"}) {
        CHECK(QApplication::focusWidget() == test.part(item));
        press(Qt::Key_Tab);
    }
    int lowest = -1;
    for (const char* name : {"autostart", "trayIcon", "choice", "formatting"}) {
        CAPTURE(name);
        QWidget* const control = test.part(name);
        REQUIRE(QApplication::focusWidget() == control);
        const int top = control->mapTo(test.page.get(), QPoint()).y();
        CHECK(top > lowest);
        lowest = top;
        const auto* ring = test.page->findChild<FocusRing*>();
        CHECK(eventually([&] { return ring->isVisible() && ring->geometry().contains(QRect(control->mapTo(test.page.get(), QPoint()), control->size())); }));
        QAccessibleInterface* const reading = QAccessible::queryAccessibleInterface(control);
        CHECK_FALSE(reading->text(QAccessible::Name).isEmpty());
        if (name != QByteArray("choice")) {
            CHECK(reading->role() == QAccessible::CheckBox);
            const bool before = isOn(name);
            press(Qt::Key_Space);
            CHECK(isOn(name) == !before);
        } else {
            CHECK(reading->text(QAccessible::Name) == u"Сразу вставлять");
            CHECK(reading->text(QAccessible::Description) == u"После выбора записи");
            press(Qt::Key_Space);
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            REQUIRE(menu);
            QTest::keyClick(menu, Qt::Key_Down);
            QTest::keyClick(menu, Qt::Key_Return);
            CHECK(reading->text(QAccessible::Name) == u"Только копировать");
            REQUIRE(eventually([&] { return test.page->isActiveWindow() && QApplication::focusWidget() == control; }));
        }
        press(Qt::Key_Tab);
    }
    CHECK(QApplication::focusWidget() == test.part("generalItem"));
    CHECK((test.values->general() == General{.hasTray = false, .choosing = {.pastes = false, .isPlain = true}}));
    CHECK(test.autostart.state() == Autostart::State::Off);
    CHECK(test.said("choiceHint") == u"Clip скопирует запись. Быстрая вставка назовёт и клавиши для вставки.");
}

TEST_CASE("Autostart switch on the page")
{
    SECTION("Autostart is switched off and on")
    {
        GeneralTest test;
        test.openPage();
        CHECK(test.isOn("autostart"));
        test.turn("autostart");
        CHECK_FALSE(test.isOn("autostart"));
        CHECK(bytesOf(test.in(test.userFolder())).contains("Hidden=true"));
        test.turn("autostart");
        CHECK(test.isOn("autostart"));
        CHECK_FALSE(QFileInfo::exists(test.in(test.userFolder())));
        CHECK(test.said("autostartHint").isEmpty());
    }
    SECTION("Own autostart file is kept")
    {
        GeneralTest test;
        test.write(test.userFolder(), "# mine\n" + entry + "X-Mine=1\n");
        test.openPage();
        CHECK(test.isOn("autostart"));
        test.turn("autostart");
        CHECK(bytesOf(test.in(test.userFolder())) == "# mine\n" + entry + "X-Mine=1\nHidden=true\n");
        test.turn("autostart");
        CHECK(bytesOf(test.in(test.userFolder())) == "# mine\n" + entry + "X-Mine=1\nHidden=false\n");
    }
    SECTION("Autostart changed outside Clip")
    {
        for (const char* line : {"Hidden=true\n", "X-GNOME-Autostart-enabled=false\n"}) {
            GeneralTest test;
            test.openPage();
            QWidget other;
            other.show();
            other.activateWindow();
            REQUIRE(QTest::qWaitForWindowActive(&other));
            test.write(test.userFolder(), entry + line);
            CHECK(test.isOn("autostart"));
            test.activate();
            CHECK(eventually([&] { return !test.isOn("autostart"); }));
            test.turn("autostart");
            CHECK(test.isOn("autostart"));
            CHECK(test.autostart.state() == Autostart::State::On);
        }
    }
    SECTION("Clip without an autostart entry")
    {
        GeneralTest test(false);
        test.openPage();
        CHECK_FALSE(test.isOn("autostart"));
        CHECK_FALSE(test.part("autostart")->isEnabled());
        CHECK(test.said("autostartHint") == u"Clip установлен без записи для автозапуска.");

        test.write(test.userFolder(), entry);
        test.page->hide();
        test.activate();
        CHECK(eventually([&] { return test.isOn("autostart"); }));
        CHECK(test.part("autostart")->isEnabled());
        CHECK(test.said("autostartHint").isEmpty());
    }
    SECTION("Autostart cannot be written")
    {
        GeneralTest test;
        test.openPage();
        REQUIRE(QDir().mkpath(test.userFolder()));
        setMode(test.userFolder(), 0500);
        test.turn("autostart");
        CHECK(test.isOn("autostart"));
        CHECK(test.said("autostartFailed").startsWith("Не удалось изменить автозапуск: "));
        CHECK(test.said("autostartFailed").size() > 40);
        setMode(test.userFolder(), 0700);
        test.turn("autostart");
        CHECK_FALSE(test.isOn("autostart"));
        CHECK(test.said("autostartFailed").isEmpty());
    }
}

TEST_CASE("Facts about this computer")
{
    GeneralTest test;
    test.open();
    test.openPage(); // the recorder has not said anything yet
    const auto says = [&](const char* name, const QString& words) {
        INFO("wanted: " << words.toStdString() << "; said: " << test.said(name).toStdString());
        const bool isSaid = eventually([&] { return test.said(name) == words; }, 1'000);
        CHECK(isSaid);
    };
    CHECK(test.said("desktop") == u"KDE Plasma, Wayland");
    SECTION("recording")
    {
        test.connectRecorder();
        says("recordingFact", "Запись истории: работает.");
        test.recording->setPaused(true);
        says("recordingFact", "Запись истории: приостановлена.");
        test.recording->pauseFor(std::chrono::minutes(60));
        says("recordingFact", "Запись истории: приостановлена до " + Wording(Language::Russian).time(test.recording->pausedUntil().value()) + ".");
        test.recording->setPaused(false);
        says("recordingFact", "Запись истории: работает.");
        test.service->failNext(StoreError::DiskFull, 1'000);
        test.copy("text");
        says("recordingFact", "Запись истории: не работает: на диске нет места.");
        test.service->failNext(StoreError::DiskFull, 0);
        says("recordingFact", "Запись истории: работает.");
        test.recorder->send(handover::State{handover::RecorderState::Unsupported, {}});
        says("recordingFact", "Запись истории: на этом рабочем столе не поддерживается.");
    }
    SECTION("hotkeys")
    {
        const HotkeyState quick = test.hotkeys.quick, history = test.hotkeys.history;
        says("hotkeysFact", "Горячие клавиши: работают.");
        test.hotkeys.set(takenKeys, history);
        says("hotkeysFact", "Горячие клавиши: занято Ctrl+Alt+V.");
        test.hotkeys.set(takenKeys, takenKeys);
        says("hotkeysFact", "Горячие клавиши: занято Ctrl+Alt+V, Ctrl+Alt+H.");
        test.hotkeys.set({.isTaken = true, .wanted = QKeySequence("Meta+Ctrl+V")}, history); // one that the user has chosen
        says("hotkeysFact", "Горячие клавиши: занято Win+Ctrl+V.");
        test.hotkeys.set(noKeys, noKeys);
        says("hotkeysFact", "Горячие клавиши: не заданы.");
        test.hotkeys.set(quick, noKeys);
        says("hotkeysFact", "Горячие клавиши: работают.");
        test.hotkeys.present = Hotkeys::Kind::None;
        test.hotkeys.set(noKeys, noKeys);
        says("hotkeysFact", "Горячие клавиши: на этом рабочем столе недоступны.");
    }
    SECTION("pasting")
    {
        const auto change = [&](PasteDesktop::Access access) {
            test.paste.where = access;
            test.paste.tellChange();
        };
        says("pasteFact", "Вставка в программы: работает.");
        change(PasteDesktop::Access::Pending);
        says("pasteFact", "Вставка в программы: проверяется.");
        change(PasteDesktop::Access::Refused);
        says("pasteFact", "Вставка в программы: рабочий стол её не разрешает, Clip копирует.");
        change(PasteDesktop::Access::None); // built for another Qt
        says("pasteFact", "Вставка в программы: нужен новый пакет Clip, пока Clip копирует.");
        test.isPlasmaWayland = false;
        test.openPage();
        says("pasteFact", "Вставка в программы: на этом рабочем столе недоступна, Clip копирует.");
        change(PasteDesktop::Access::Ready);
        says("pasteFact", "Вставка в программы: работает.");
    }
}

TEST_CASE("Facts about GNOME")
{
    qputenv("XDG_CURRENT_DESKTOP", "GNOME");
    qputenv("WAYLAND_DISPLAY", "wayland-0");
    const auto restore = qScopeGuard([] {
        qunsetenv("XDG_CURRENT_DESKTOP");
        qunsetenv("WAYLAND_DISPLAY");
    });
    PlayedGnome gnome;
    gnome.set(PlayedGnome::Active, true);
    GeneralTest test;
    test.isGnome = true;
    test.isPlasmaWayland = false;
    test.settings.extension = {.holdMs = 100, .silenceMs = 400, .askMs = 50};
    test.settings.olderMs = 300;
    const HotkeyState quick = test.hotkeys.quick, history = test.hotkeys.history;
    const HotkeyState waiting{.wanted = defaultHotkey(Function::Quick)};
    const auto connect = [&](bool on) { // the extension, which holds the hotkeys and pastes
        test.recording->setDesktopConnected(on);
        test.paste.where = on ? PasteDesktop::Access::Ready : PasteDesktop::Access::None;
        test.paste.tellChange();
        test.hotkeys.set(on ? quick : waiting, on ? history : waiting);
    };
    const auto say = [&](const QString& hotkeys, const QString& paste) {
        INFO("wanted: " << hotkeys.toStdString() << " " << paste.toStdString());
        const bool isSaid = eventually([&] {
            return test.said("hotkeysFact") == "Горячие клавиши: " + hotkeys && test.said("pasteFact") == "Вставка в программы: " + paste;
        }, 1'000);
        INFO("said: " << test.said("hotkeysFact").toStdString() << " " << test.said("pasteFact").toStdString());
        CHECK(isSaid);
    };
    test.hotkeys.present = Hotkeys::Kind::Gnome;
    test.hotkeys.quick = test.hotkeys.history = waiting;
    test.paste.where = PasteDesktop::Access::Pending;
    test.open();
    test.connectRecorder();
    test.openPage();
    say("проверяются.", "проверяется."); // the first seconds
    connect(true);
    say("работают.", "работает.");
    test.hotkeys.set(waiting, waiting); // before the answer which ones are free
    say("проверяются.", "работает.");
    test.hotkeys.set(noKeys, noKeys); // the user has removed both
    say("не заданы.", "работает.");
    test.hotkeys.set(takenKeys, history);
    say("занято Ctrl+Alt+V.", "работает.");

    const auto send = [&](handover::RecorderState state, const char* reason) { test.recorder->send(handover::State{state, QString::fromLatin1(reason)}); };
    SECTION("the extension is switched off, and on while the page is open")
    {
        gnome.set(PlayedGnome::Inactive, false);
        connect(false);
        send(handover::RecorderState::NotWorking, "waiting-for-extension");
        say("нужно расширение Clip для GNOME.", "нужно расширение Clip для GNOME, пока Clip копирует.");
        gnome.set(PlayedGnome::Active, true);
        send(handover::RecorderState::Recording, "");
        connect(true);
        say("работают.", "работает.");
    }
    SECTION("it waits for the next login")
    {
        connect(false);
        send(handover::RecorderState::NotWorking, "extension-version");
        say("заработают после следующего входа в систему.", "заработает после следующего входа в систему, пока Clip копирует.");
    }
    SECTION("GNOME is newer than Clip")
    {
        gnome.set(PlayedGnome::OutOfDate, true);
        connect(false);
        send(handover::RecorderState::NotWorking, "waiting-for-extension");
        say("заработают после обновления Clip.", "заработает после обновления Clip, пока Clip копирует.");
    }
    SECTION("the extension has stopped with an error")
    {
        gnome.set(PlayedGnome::Error, true, "x");
        connect(false);
        send(handover::RecorderState::NotWorking, "waiting-for-extension");
        say("заработают после следующего входа в систему.", "заработает после следующего входа в систему, пока Clip копирует.");
    }
    SECTION("an own copy is in the way")
    {
        const DataFolders folders;
        const ExtensionFiles own(folders.user(), R"({"shell-version": ["48"]})"), installed(folders.system(), R"({"shell-version": ["52"]})");
        connect(false);
        SECTION("it does not record") { send(handover::RecorderState::NotWorking, "extension-version"); }
        SECTION("it records, but has no hotkeys and does not paste") { REQUIRE(eventually([&] { return test.recording->isExtensionOlder(); })); }
        say("мешает отдельная копия расширения Clip.", "мешает отдельная копия расширения Clip, пока Clip копирует."); // no login helps
    }
    SECTION("only the recorder cannot work with it")
    {
        connect(true);
        send(handover::RecorderState::NotWorking, "extension-version");
        REQUIRE(eventually([&] { return test.recording->extensionTrouble().has_value(); }));
        say("работают.", "работает.");
    }
    SECTION("an older one that records but does not paste")
    {
        connect(false);
        say("проверяются.", "проверяется.");
        say("заработают после следующего входа в систему.", "заработает после следующего входа в систему, пока Clip копирует.");
        connect(true);
        say("работают.", "работает.");
    }
    SECTION("the screen is locked")
    {
        gnome.set(PlayedGnome::Inactive, true);
        connect(false);
        send(handover::RecorderState::NotWorking, "waiting-for-extension");
        QTest::qWait(600);
        say("проверяются.", "проверяется.");
    }
}

TEST_CASE("Recording that is starting is named on the page")
{
    qputenv("XDG_CURRENT_DESKTOP", "GNOME");
    qputenv("WAYLAND_DISPLAY", "wayland-0");
    const auto restore = qScopeGuard([] {
        qunsetenv("XDG_CURRENT_DESKTOP");
        qunsetenv("WAYLAND_DISPLAY");
    });
    GeneralTest test;
    test.settings.extension = {.holdMs = 60'000, .silenceMs = 60'000, .askMs = 60'000};
    test.open();
    test.connectRecorder(handover::RecorderState::NotWorking);
    test.recorder->send(handover::State{handover::RecorderState::NotWorking, QStringLiteral("waiting-for-extension")});
    REQUIRE(eventually([&] { return test.recording->state() == Recording::State::Starting; }));
    test.openPage();
    CHECK(test.said("recordingFact") == u"Запись истории: запускается.");
}

TEST_CASE("Choice on the page that cannot be saved")
{
    GeneralTest test;
    test.openPage();
    CHECK(test.said("notSaved").isEmpty());
    REQUIRE(QDir().mkpath(QFileInfo(test.settingsPath()).path()));
    setMode(QFileInfo(test.settingsPath()).path(), 0500);
    test.turn("formatting");
    CHECK(test.isOn("formatting"));
    CHECK(test.said("notSaved") == u"Настройки не удалось сохранить. Они действуют, пока Clip работает.");
    setMode(QFileInfo(test.settingsPath()).path(), 0700);
    test.turn("trayIcon");
    CHECK(test.said("notSaved").isEmpty());
    CHECK((Settings(test.settingsPath()).general() == General{.hasTray = false, .choosing = {.isPlain = true}}));
}

TEST_CASE("Size is still mentioned after only the general page")
{
    constexpr qint64 gigabyte = 1'000'000'000;
    bool isLarge = false; // the main window mentions the size at once while it is open
    GeneralTest test;
    test.times.bytes = [&] { return isLarge ? gigabyte : 0; };
    test.times.everyMs = 40;
    test.open();
    test.window->hide();
    isLarge = true;
    REQUIRE(eventually([&] { return test.retention->largeSize().has_value(); }));
    test.openPage();
    QTest::qWait(200);
    CHECK(test.values->sizeTold() == 0);
    SECTION("in the main window")
    {
        test.page->close();
        test.window->showFresh();
        CHECK(eventually([&] { return test.child("historyLarge")->isVisible(); }));
    }
    SECTION("on its own page")
    {
        test.page->showPage(SettingsPage::History);
    }
    CHECK(test.values->sizeTold() == gigabyte);
}

TEST_CASE("General page in both languages and themes")
{
    const QFont before = QApplication::font();
    const auto restore = qScopeGuard([&] { QApplication::setFont(before); });
    QFont font = before;
    font.setPixelSize(GENERATE(15, 30));
    QApplication::setFont(font);
    GeneralTest test;
    test.settings.olderMs = 50;
    test.language = GENERATE(Language::Russian, Language::English);
    const bool isDark = GENERATE(false, true);
    test.scheme.set(isDark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
    test.openPage();
    const auto save = [&](const char* name) { // for people to look at
        QTest::qWait(100);
        if (font.pixelSize() == 15)
            test.page->grab().save(QString("general-%1-%2-%3.png").arg(name, test.language == Language::Russian ? "ru" : "en", isDark ? "dark" : "light"));
    };
    save("page");
    // With the longest lines, and with all that can appear.
    test.isGnome = true;
    test.isPlasmaWayland = true;
    test.openPage();
    test.hotkeys.set(test.hotkeys.quick, noKeys);
    test.paste.where = PasteDesktop::Access::None;
    test.paste.tellChange();
    test.recording->pauseFor(std::chrono::minutes(60));
    REQUIRE(QDir().mkpath(test.userFolder()));
    setMode(test.userFolder(), 0500);
    const QString folder = QFileInfo(test.settingsPath()).path();
    setMode(folder, 0500);
    test.turn("autostart");
    test.turn("formatting");
    CHECK_FALSE(test.said("autostartFailed").isEmpty());
    CHECK_FALSE(test.said("notSaved").isEmpty());
    test.page->resize(test.page->minimumSize());
    QTest::qWait(100);
    checkLook(test.page.get());
    test.connectRecorder();
    test.hotkeys.present = Hotkeys::Kind::Gnome;
    test.recording->setDesktopConnected(false);
    REQUIRE(eventually([&] { return test.recording->isExtensionOlder(); }));
    QTest::qWait(100);
    checkLook(test.page.get());
    const auto* page = test.page->findChild<QScrollArea*>("page");
    CHECK(page->widget()->width() <= page->viewport()->width()); // it only scrolls down
    CHECK(page->viewport()->grab().toImage().pixelColor(5, 5) == coloursOf(isDark).win);
    save("everything");
    page->verticalScrollBar()->setValue(page->verticalScrollBar()->maximum());
    save("gnome");
    setMode(test.userFolder(), 0700);
    setMode(folder, 0700);
}

TEST_CASE("Names of the desktops")
{
    CHECK(desktopName("KDE", true) == u"KDE Plasma, Wayland");
    CHECK(desktopName("KDE", false) == u"KDE Plasma, X11");
    CHECK(desktopName("ubuntu:GNOME", true) == u"GNOME, Wayland");
    CHECK(desktopName("XFCE:Other", false) == u"XFCE, X11");
    CHECK(desktopName("", false) == u"X11");
}
