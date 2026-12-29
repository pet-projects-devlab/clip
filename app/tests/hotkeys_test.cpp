#include "desktop_fixture.hpp"
#include "hotkeys.hpp"
#include "paste_fixture.hpp"
#include "program.hpp"
#include "recording_window_fixture.hpp"

#include <KGlobalAccel>
#include <KGlobalShortcutInfo>

#include <QDBusConnectionInterface>
#include <QMenu>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

const KWin::Options plasma{.hasShortcuts = true};

QStringList ownersOf(const QKeySequence& keys)
{
    QStringList result;
    for (const KGlobalShortcutInfo& info : KGlobalAccel::globalShortcutsByKey(keys))
        result << info.componentUniqueName();
    return result;
}

void setKeymap(const QStringList& arguments)
{
    REQUIRE(QProcess::execute("setxkbmap", arguments) == 0);
    QTest::qWait(300); // Clip waits a moment for further changes
}

bool opens(QuickClip& clip, const Desktop& desktop, const QString& keys)
{
    desktop.press({keys});
    const bool isOpen = eventually([&] { return clip.windows().size() == 1; }, 1'000);
    if (isOpen)
        desktop.press({clip.windows().first().isInTaskbar ? "alt+f4" : "esc"});
    CHECK(clip.isOpen(false));
    return isOpen;
}

// Ctrl+Alt+V, Esc, Ctrl+Alt+V twice, and Ctrl+Alt+H with the main window closed and covered.
void checkBoth(QuickClip& clip, Desktop& desktop)
{
    Field field(desktop);
    desktop.press({"ctrl+alt+v"});
    REQUIRE(clip.isOpen());
    REQUIRE(field.becomesActive(false));
    CHECK_FALSE(clip.windows().first().isInTaskbar);
    desktop.press({"esc"});
    REQUIRE(clip.isOpen(false));
    REQUIRE(field.becomesActive());
    desktop.press({"ctrl+alt+v"});
    REQUIRE(clip.isOpen());
    desktop.press({"ctrl+alt+v"});
    REQUIRE(clip.isOpen(false));
    CHECK(field.text().isEmpty());

    const auto isInFront = [&] {
        return eventually([&] {
            const QList<Seen> windows = clip.windows();
            return windows.size() == 1 && windows.first().isInTaskbar && windows.first().isActive;
        });
    };
    desktop.press({"ctrl+alt+h"});
    CHECK(isInFront());
    Field above(desktop, "org.example.above");
    CHECK_FALSE(clip.windows().first().isActive);
    desktop.press({"ctrl+alt+h"});
    CHECK(isInFront());
    CHECK(above.becomesActive(false));
    if (desktop.isWayland) {
        desktop.kwin->run("workspace.activeWindow.minimized = true;", "minimise");
        QTest::qWait(300);
        CHECK_FALSE(clip.windows().first().isActive);
        desktop.press({"ctrl+alt+h"});
        CHECK(isInFront());
    }
}

// Of a desktop that the test plays.
class PlayedHotkeys : public Hotkeys {
public:
    explicit PlayedHotkeys(Kind kind) : m_kind(kind) {}
    Kind kind() const override { return m_kind; }
    HotkeyState state(Function function) const override
    {
        switch (function) {
        case Function::Quick: return quick;
        case Function::History: return history;
        case Function::Plain: return plain;
        }
        return {};
    }

    HotkeyState quick{defaultHotkey(Function::Quick), false, {}};
    HotkeyState history{defaultHotkey(Function::History), false, {}};
    HotkeyState plain;

private:
    const Kind m_kind;
};

const char* const takenOnPlasma = "Сочетание Ctrl+Alt+V («Быстрая вставка») уже занято программой «other». Выберите другое в настройках системы или "
                                  "назначьте сами сочетание для команды clip --quick.";
const char* const takenOnX11 = "Сочетание Ctrl+Alt+V («Быстрая вставка») уже занято другой программой. Назначьте в настройках системы своё "
                               "сочетание для команды clip --quick.";

// The part of Clip that talks to the desktop, here in the test, with the main window beside it.
class WindowWithHotkeys : public RecordingWindow {
public:
    explicit WindowWithHotkeys(std::unique_ptr<Hotkeys> made, Language spoken = Language::Russian) : hotkeys(std::move(made))
    {
        language = spoken;
        beforeOpening = [this, before = beforeOpening](HistoryService& service) {
            before(service);
            window->attach(*hotkeys);
        };
        open();
        window->activateWindow();
    }
    ~WindowWithHotkeys() { window.reset(); }
    [[nodiscard]] bool tells(const QString& words)
    {
        return eventually([&] { return child("hotkeyTaken")->isVisible() && label("hotkeyTaken") == words; });
    }
    QStringList menu(int chosen = -1)
    {
        click("menu");
        auto* menu = window->findChild<QMenu*>();
        REQUIRE(menu);
        QStringList texts;
        for (const QAction* action : menu->actions()) {
            if (!action->isSeparator())
                texts << action->text();
        }
        if (chosen >= 0)
            menu->actions().at(chosen)->trigger();
        menu->close();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        return texts;
    }

    std::unique_ptr<Hotkeys> hotkeys;
};

// A window that takes over what the program has stored about the combinations.
void checkNoMessage(const QuickClip& ended, const QKeySequence& works)
{
    qputenv("XDG_CONFIG_HOME", ended.environment.value("XDG_CONFIG_HOME").toUtf8());
    WindowWithHotkeys test(makePlasmaHotkeys(Wording(Language::Russian)));
    qunsetenv("XDG_CONFIG_HOME");
    REQUIRE(eventually([&] { return test.hotkeys->state(Function::History).works == defaultHotkey(Function::History); }));
    CHECK(test.hotkeys->state(Function::Quick).works == works);
    CHECK_FALSE(test.child("hotkeyTaken")->isVisible());
}

} // namespace

TEST_CASE("Combination taken on Plasma")
{
    Desktop desktop(true, plasma);
    OtherProgram other(thisProgram(), {"--plasma-hotkey", "other", "Ctrl+Alt+V"});
    other.waitForOutput();
    REQUIRE(other.output() == "has Ctrl+Alt+V\n");
    {
        QuickClip clip(desktop, {"alpha"});
        CHECK(ownersOf(defaultHotkey(Function::Quick)) == QStringList{"other"});
        CHECK_FALSE(opens(clip, desktop, "ctrl+alt+v"));
        CHECK(eventually([&] { return other.output().contains("pressed"); }));
        CHECK(opens(clip, desktop, "ctrl+alt+h"));
        clip.command();
        CHECK(clip.isOpen());
    }
    // What the window says about it.
    const QTemporaryDir config;
    qputenv("XDG_CONFIG_HOME", config.path().toUtf8());
    WindowWithHotkeys test(makePlasmaHotkeys(Wording(Language::Russian)));
    qunsetenv("XDG_CONFIG_HOME");
    CHECK(test.tells(takenOnPlasma));
    CHECK(test.child("hotkeyTakenButton")->isVisible());
    CHECK(test.hotkeys->state(Function::History).works == defaultHotkey(Function::History));
}

TEST_CASE("Taken combination becomes free")
{
    Desktop desktop(true, plasma);
    auto other = std::make_unique<OtherProgram>(thisProgram(), QStringList{"--plasma-hotkey", "other", "Ctrl+Alt+V"});
    other->waitForOutput();
    QuickClip clip(desktop, {"alpha"});
    CHECK_FALSE(opens(clip, desktop, "ctrl+alt+v"));
    clip.end();
    setInPlasma("other-action", {}, "other");
    clip.start();
    CHECK(eventually([&] { return ownersOf(defaultHotkey(Function::Quick)) == QStringList{"org.clip.Clip"}; }));
    CHECK(opens(clip, desktop, "ctrl+alt+v"));
    clip.end();
    checkNoMessage(clip, defaultHotkey(Function::Quick));
}

TEST_CASE("Combination taken on X11")
{
    OtherProgram other(thisProgram(), {"--x11-hotkey"});
    other.waitForOutput();
    REQUIRE(other.output() == "has\n");
    WindowWithHotkeys test(makeX11Hotkeys());
    CHECK(test.tells(takenOnX11));
    CHECK_FALSE(test.child("hotkeyTakenButton")->isVisible());
    QSignalSpy pressed(test.hotkeys.get(), &Hotkeys::pressed);
    const Desktop desktop(false);
    desktop.press({"ctrl+alt+v"});
    desktop.press({"ctrl+alt+h"});
    REQUIRE(eventually([&] { return !pressed.isEmpty(); }));
    CHECK(pressed.size() == 1);
    CHECK(pressed.first().first().value<Function>() == Function::History);
}

TEST_CASE("Message about a combination is dismissed")
{
    auto played = std::make_unique<PlayedHotkeys>(Hotkeys::Kind::Plasma);
    PlayedHotkeys& hotkeys = *played;
    hotkeys.quick = {{}, true, "other"};
    WindowWithHotkeys test(std::move(played));
    CHECK(test.tells(takenOnPlasma));
    for (const bool dark : {true, false}) {
        test.scheme.set(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
        CHECK(test.child("hotkeyTaken")->palette().color(QPalette::WindowText) == coloursOf(dark).later);
    }
    hotkeys.history = {{}, true, "R&D <b>tools</b>"};
    emit hotkeys.changed();
    CHECK(test.tells(QString(takenOnPlasma) + "\nСочетание Ctrl+Alt+H («Вся история») уже занято программой «R&D <b>tools</b>». Выберите другое в "
                                              "настройках системы или назначьте сами сочетание для команды clip."));
    test.click("hotkeyTakenDismiss");
    CHECK_FALSE(test.child("hotkeyTaken")->isVisible());
    test.window->close();
    emit hotkeys.changed();
    test.window->showFresh();
    REQUIRE(test.settled());
    CHECK_FALSE(test.child("hotkeyTaken")->isVisible());
}

TEST_CASE("Menu names the hotkeys")
{
    SECTION("on Plasma")
    {
        auto played = std::make_unique<PlayedHotkeys>(Hotkeys::Kind::Plasma);
        PlayedHotkeys& hotkeys = *played;
        WindowWithHotkeys test(std::move(played));
        hotkeys.quick.works = QKeySequence("Meta+B");
        emit hotkeys.changed();
        CHECK(test.menu() == QStringList{"Быстрая вставка: Meta+B", "Вся история: Ctrl+Alt+H", "Вставить без оформления: не задано", "Скрыть просмотр", "Настройки…", "Завершить Clip"});
        // There is no systemsettings here.
        test.menu(0);
        CHECK(eventually([&] { return test.child("changeFailed")->isVisible(); }));
        CHECK(test.label("changeFailed") == u"Не удалось открыть настройки системы.");
    }
    SECTION("on X11")
    {
        WindowWithHotkeys test(std::make_unique<PlayedHotkeys>(Hotkeys::Kind::X11));
        CHECK(test.menu(2).value(2) == u"Вставить без оформления: не задано");
        CHECK(test.child("hotkeyHelp")->isVisible());
        CHECK(test.label("hotkeyHelp")
              == u"Вставлять без оформления можно своим сочетанием: в настройках клавиатуры добавьте команду clip --paste-plain.");
    }
    SECTION("on GNOME")
    {
        const bool isConnected = GENERATE(true, false); // to the extension
        auto played = std::make_unique<PlayedHotkeys>(Hotkeys::Kind::Gnome);
        if (!isConnected)
            played->quick = played->history = {};
        WindowWithHotkeys test(std::move(played));
        CHECK_FALSE(test.child("hotkeyTaken")->isVisible());
        CHECK_FALSE(test.child("hotkeyHelp")->isVisible());
        CHECK(test.menu(0) == (isConnected ? QStringList{"Быстрая вставка: Ctrl+Alt+V", "Вся история: Ctrl+Alt+H", "Скрыть просмотр", "Настройки…", "Завершить Clip"}
                                           : QStringList{"Быстрая вставка: не задано", "Вся история: не задано", "Скрыть просмотр", "Настройки…", "Завершить Clip"}));
        CHECK(test.label("hotkeyHelp") == u"Clip можно открыть своим сочетанием: в настройках клавиатуры добавьте команду clip --quick.");
    }
    SECTION("in another session of Wayland")
    {
        WindowWithHotkeys test(std::make_unique<PlayedHotkeys>(Hotkeys::Kind::None));
        static_cast<PlayedHotkeys&>(*test.hotkeys).quick = static_cast<PlayedHotkeys&>(*test.hotkeys).history = {};
        CHECK_FALSE(test.child("hotkeyTaken")->isVisible());
        CHECK_FALSE(test.child("hotkeyHelp")->isVisible());
        CHECK(test.menu(0) == QStringList{"Быстрая вставка: не задано", "Вся история: не задано", "Скрыть просмотр", "Настройки…", "Завершить Clip"});
        CHECK(test.child("hotkeyHelp")->isVisible());
        CHECK(test.label("hotkeyHelp") == u"Clip можно открыть своим сочетанием: в настройках клавиатуры добавьте команду clip --quick.");
    }
}

TEST_CASE("Longest message about a combination fits into the smallest window")
{
    for (const Language language : {Language::Russian, Language::English}) {
        auto played = std::make_unique<PlayedHotkeys>(Hotkeys::Kind::Plasma);
        played->quick = played->history = {{}, true, "A program with an unusually long name for its settings"};
        WindowWithHotkeys test(std::move(played), language);
        test.window->resize(test.window->minimumSize());
        QTest::qWait(100);
        CHECK(test.window->size() == test.window->minimumSize());
        const auto* message = test.child<QLabel>("hotkeyTaken");
        CHECK(message->height() >= message->heightForWidth(message->width()));
        CHECK(test.view()->height() > 100);
        test.window->grab().save(language == Language::Russian ? "hotkeys-taken-ru.png" : "hotkeys-taken-en.png");
    }
}

TEST_CASE("Hotkeys on KDE Wayland")
{
    Desktop desktop(true, plasma);
    QuickClip clip(desktop, {"alpha"});
    checkBoth(clip, desktop);
}

TEST_CASE("Hotkeys on X11")
{
    Desktop desktop(false);
    QuickClip clip(desktop, {"alpha"});
    const QStringList locks = GENERATE(QStringList(), QStringList{"capslock"}, QStringList{"numlock"}, QStringList{"capslock", "numlock"});
    INFO(locks.join('+').toStdString());
    if (!locks.isEmpty())
        desktop.press(locks);
    checkBoth(clip, desktop);
    if (!locks.isEmpty())
        desktop.press(locks);
}

TEST_CASE("Hotkeys with the Russian layout")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    KWin::Options options = plasma;
    options.layouts = "ru,us";
    Desktop desktop(isWayland, options);
    if (!isWayland)
        setKeymap({"-layout", "ru,us"});
    {
        QuickClip clip(desktop, {"alpha"});
        Field field(desktop);
        desktop.press({"a"});
        CHECK(field.gets("ф"));
        checkBoth(clip, desktop);
    }
    if (!isWayland)
        setKeymap({"-layout", "us"});
}

TEST_CASE("Keymap changes while Clip runs")
{
    Desktop desktop(false);
    QuickClip clip(desktop, {"alpha"});
    CHECK(opens(clip, desktop, "ctrl+alt+v"));
    setKeymap({"-layout", "us", "-variant", "dvorak"});
    CHECK(opens(clip, desktop, "ctrl+alt+dot")); // where the v is now
    CHECK_FALSE(opens(clip, desktop, "ctrl+alt+v"));
    setKeymap({"-layout", "ru"}); // no v at all: its usual place
    CHECK(opens(clip, desktop, "ctrl+alt+v"));
    setKeymap({"-layout", "us"});
    CHECK(opens(clip, desktop, "ctrl+alt+v"));
}

TEST_CASE("Hotkeys end with Clip")
{
    Desktop desktop(false);
    QuickClip clip(desktop, {"alpha"});
    const auto ask = [] {
        OtherProgram other(thisProgram(), {"--x11-hotkey"});
        other.waitForOutput();
        return other.output();
    };
    CHECK(ask() == "taken\n");
    clip.end();
    CHECK(ask() == "has\n");
}

TEST_CASE("Hotkey held down")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland, plasma);
    QuickClip clip(desktop, {"alpha"});
    const Field field(desktop);
    OtherProgram keys(CLIP_KEYS, (isWayland ? QStringList() : QStringList{"--x11"})
                                     + QStringList{"down:ctrl", "down:alt", "down:v", "wait:2000", "up:v", "up:alt", "up:ctrl"});
    QTest::qWait(1'000);
    for (int i = 0; i < 5; ++i) {
        CHECK(clip.windows().size() == 1);
        QTest::qWait(100);
    }
    REQUIRE(keys.wait() == 0);
    QTest::qWait(200);
    CHECK(clip.windows().size() == 1);
}

TEST_CASE("Hotkey changed in the system settings")
{
    Desktop desktop(true, plasma);
    QuickClip clip(desktop, {"alpha"});
    REQUIRE(opens(clip, desktop, "ctrl+alt+v"));
    setInPlasma("quick-paste", QKeySequence("Meta+B"));
    for (const bool isRestarted : {false, true}) {
        INFO(isRestarted);
        if (isRestarted) {
            clip.end();
            clip.start();
            QTest::qWait(500);
        }
        CHECK(opens(clip, desktop, "meta+b"));
        CHECK_FALSE(opens(clip, desktop, "ctrl+alt+v"));
    }
}

TEST_CASE("Hotkey removed in the system settings")
{
    Desktop desktop(true, plasma);
    QuickClip clip(desktop, {"alpha"});
    REQUIRE(opens(clip, desktop, "ctrl+alt+v"));
    setInPlasma("quick-paste", {});
    CHECK_FALSE(opens(clip, desktop, "ctrl+alt+v"));
    clip.end();
    OtherProgram other(thisProgram(), {"--plasma-hotkey", "other", "Ctrl+Alt+V"});
    other.waitForOutput();
    CHECK(other.output() == "has Ctrl+Alt+V\n");
    clip.start();
    QTest::qWait(500);
    CHECK_FALSE(opens(clip, desktop, "ctrl+alt+v"));
    CHECK(eventually([&] { return other.output().contains("pressed"); }));
    CHECK(ownersOf(defaultHotkey(Function::Quick)) == QStringList{"other"});
    CHECK(opens(clip, desktop, "ctrl+alt+h") == true);
    clip.end();
    checkNoMessage(clip, {});
}

TEST_CASE("Hotkey for pasting without formatting")
{
    Desktop desktop(true, plasma);
    const QKeySequence keys("Meta+Shift+V");
    {
        const QTemporaryDir config;
        qputenv("XDG_CONFIG_HOME", config.path().toUtf8());
        WindowWithHotkeys test(makePlasmaHotkeys(Wording(Language::Russian)));
        qunsetenv("XDG_CONFIG_HOME");
        REQUIRE(eventually([&] { return !test.hotkeys->state(Function::History).works.isEmpty(); }));
        CHECK(test.menu().value(2) == u"Вставить без оформления: не задано");
        CHECK(test.hotkeys->state(Function::Plain) == HotkeyState());
        CHECK_FALSE(test.child("hotkeyTaken")->isVisible());
        setInPlasma("paste-plain", keys);
        CHECK(eventually([&] { return test.hotkeys->state(Function::Plain).works == keys; }));
        CHECK(test.menu().value(2) == u"Вставить без оформления: Meta+Shift+V");
        CHECK_FALSE(test.child("hotkeyTaken")->isVisible());
    }
    // Plasma keeps it for the real one.
    PastingClip test(desktop, {});
    PasteTarget target(desktop);
    const Offering offer({"--text", "bold words", "--html", "<b>bold words</b>"});
    desktop.press({"meta+shift+v"});
    CHECK(target.gets("bold words"));
    CHECK(target.count("<b>bold words</b>") == 0);
    CHECK(eventually([&] { return target.keys().contains("up 37"); }));
    QTest::qWait(1'200);
    CHECK(test.told().isEmpty());
}

TEST_CASE("Combinations of an earlier build")
{
    Desktop desktop(true, plasma);
    {
        OtherProgram earlier(thisProgram(), {"--plasma-hotkey", "clip", "Ctrl+Alt+V"});
        earlier.waitForOutput();
        REQUIRE(earlier.output() == "has Ctrl+Alt+V\n");
    }
    QuickClip clip(desktop, {"alpha"});
    CHECK(eventually([&] { return ownersOf(defaultHotkey(Function::Quick)) == QStringList{"org.clip.Clip"}; }));
    CHECK(opens(clip, desktop, "ctrl+alt+v"));
    clip.end();
    checkNoMessage(clip, defaultHotkey(Function::Quick));
}

TEST_CASE("Combination given away under an earlier build")
{
    // Clip's own note that the combination works is one about the earlier name.
    Desktop desktop(true, plasma);
    QuickClip clip(desktop, {"alpha"});
    REQUIRE(opens(clip, desktop, "ctrl+alt+v"));
    killProcess(clip.clips().value(0), SIGTERM); // after a crash the combinations would stay its own
    REQUIRE(clip.haveEnded(5'000));
    REQUIRE(KGlobalAccel::cleanComponent("org.clip.Clip"));
    {
        OtherProgram earlier(thisProgram(), {"--plasma-hotkey", "clip", "Meta+F5"});
        earlier.waitForOutput();
    }
    OtherProgram owner(thisProgram(), {"--plasma-hotkey", "other", "Ctrl+Alt+V"});
    owner.waitForOutput();
    REQUIRE(owner.output() == "has Ctrl+Alt+V\n");
    clip.start();
    QTest::qWait(500);
    CHECK_FALSE(opens(clip, desktop, "ctrl+alt+v"));
    CHECK(ownersOf(defaultHotkey(Function::Quick)) == QStringList{"other"});
    CHECK(opens(clip, desktop, "ctrl+alt+h"));
}

TEST_CASE("Start does not wait for Plasma's hotkeys")
{
    // On X11, because without KWin there is no service, and Clip has to run before it.
    Desktop desktop(false);
    qputenv("XDG_CURRENT_DESKTOP", "KDE");
    RunningClip clip(RunningClip::Real, {"QT_QPA_PLATFORM=xcb", "XDG_CURRENT_DESKTOP=KDE"}); // looks whether it records
    qunsetenv("XDG_CURRENT_DESKTOP");
    REQUIRE_FALSE(QDBusConnection::sessionBus().interface()->isServiceRegistered("org.kde.kglobalaccel").value());
    const KWin later(plasma);
    CHECK(eventually([&] { return ownersOf(defaultHotkey(Function::Quick)) == QStringList{"org.clip.Clip"}; }, 10'000));
    CHECK(eventually([&] { return ownersOf(defaultHotkey(Function::History)) == QStringList{"org.clip.Clip"}; })); // a moment later
}

TEST_CASE("Words when the extension has been turned on")
{
    PlayedHotkeys hotkeys(Hotkeys::Kind::Gnome);
    const auto says = [&](const char* russian, const char* english) {
        CHECK(readyText(hotkeys, Wording(Language::Russian)) == QString::fromUtf8(russian));
        CHECK(readyText(hotkeys, Wording(Language::English)) == QString::fromUtf8(english));
    };
    const HotkeyState taken{{}, true, {}};
    says("Готово: Ctrl+Alt+V — быстрая вставка, Ctrl+Alt+H — вся история", "Ready: Ctrl+Alt+V is quick paste, Ctrl+Alt+H the whole history");
    hotkeys.history = taken;
    says("Готово: Ctrl+Alt+V — быстрая вставка", "Ready: Ctrl+Alt+V is quick paste");
    hotkeys.quick = taken;
    says("", "");
    hotkeys.history = {defaultHotkey(Function::History), false, {}};
    says("Готово: Ctrl+Alt+H — вся история", "Ready: Ctrl+Alt+H is the whole history");

}

TEST_CASE("What a combination in Plasma means")
{
    const QKeySequence wanted = defaultHotkey(Function::Quick), chosen("Meta+B"), none;
    using enum HotkeyNote;
    struct Row {
        HotkeyNote note;
        QKeySequence given;
        bool hasOtherOwner;
        HotkeyMeaning meaning;
    };
    for (const Row& row : {
             Row{Never, wanted, false, HotkeyMeaning::Works},
             Row{Never, chosen, true, HotkeyMeaning::Works},
             Row{Taken, wanted, false, HotkeyMeaning::Works},
             Row{Works, chosen, true, HotkeyMeaning::Works},
             Row{Works, wanted, true, HotkeyMeaning::Works}, // Clip was first
             Row{Never, none, true, HotkeyMeaning::Taken},
             Row{Taken, none, true, HotkeyMeaning::Taken},
             Row{Never, wanted, true, HotkeyMeaning::Taken}, // Plasma 6.8 says both have it
             Row{Taken, wanted, true, HotkeyMeaning::Taken},
             Row{Never, none, false, HotkeyMeaning::Free},
             Row{Taken, none, false, HotkeyMeaning::Free},
             Row{Works, none, false, HotkeyMeaning::Removed},
             Row{Works, none, true, HotkeyMeaning::Removed},
         }) {
        INFO(int(row.note) << ' ' << row.given.toString().toStdString() << ' ' << row.hasOtherOwner);
        CHECK(meaningOf(row.note, row.given, wanted, row.hasOtherOwner) == row.meaning);
    }
    CHECK(mayAskForHotkey(Never, false));
    CHECK_FALSE(mayAskForHotkey(Never, true));
    CHECK_FALSE(mayAskForHotkey(Taken, true));
    CHECK(mayAskForHotkey(Works, true));
}
