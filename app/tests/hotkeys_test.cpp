#include "desktop_fixture.hpp"
#include "hotkeys.hpp"

#include <KGlobalAccel>
#include <KGlobalShortcutInfo>

#include <QDBusConnectionInterface>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

const KWin::Options plasma{.hasShortcuts = true};

// As the page of Plasma's settings does it. Plasma tells Clip.
void setInPlasma(const QString& action, const QKeySequence& keys)
{
    QDBusMessage call = QDBusMessage::createMethodCall("org.kde.kglobalaccel", "/kglobalaccel", "org.kde.KGlobalAccel", "setForeignShortcut");
    call << QStringList{"clip", action, "Clip", action} << QVariant::fromValue(QList<int>{keys.isEmpty() ? 0 : keys[0].toCombined()});
    const QDBusMessage answer = QDBusConnection::sessionBus().call(call);
    INFO(answer.errorMessage().toStdString());
    REQUIRE(answer.type() == QDBusMessage::ReplyMessage);
}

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
        desktop.press({"esc"});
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

} // namespace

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
    CHECK(eventually([&] { return ownersOf(defaultHotkey(Function::Quick)) == QStringList{"clip"}; }, 10'000));
    CHECK(ownersOf(defaultHotkey(Function::History)) == QStringList{"clip"});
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
