#include "desktop_fixture.hpp"
#include "quick_place.hpp"

#include <QDBusConnectionInterface>
#include <QGuiApplication>
#include <QScreen>

#include <string_view>

using namespace clip;
using namespace clip::test;

TEST_CASE("Opens over the active program")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    QuickClip clip(desktop, {"beta", "alpha", "gamma"});
    Field field(desktop);
    clip.command();
    REQUIRE(field.becomesActive(false));
    desktop.press({"b", "e", "t"}); // at once
    const QList<Seen> windows = clip.windows();
    REQUIRE(windows.size() == 1);
    const Seen quick = windows.first();
    const QSize screen = isWayland ? KWin::Options().size : QGuiApplication::primaryScreen()->size();
    const QPoint off = quick.frame.center() - QRect({}, screen).center();
    CHECK(std::abs(off.x()) <= 1);
    CHECK(std::abs(off.y()) <= 1);
    CHECK_FALSE(quick.isInTaskbar);
    CHECK(quick.isAbove);
    // The letters are in its search: Enter chooses what they find.
    desktop.press({"enter"});
    REQUIRE(clip.isOpen(false));
    REQUIRE(field.becomesActive());
    if (!isWayland) // there Clip pastes by itself
        desktop.press({"ctrl+v"});
    CHECK(field.gets("beta"));
    CHECK(clip.has({"gamma", "alpha", "beta"})); // not recorded again
}

TEST_CASE("Opens the same way each time")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    QuickClip clip(desktop, {"alpha"});
    Field field(desktop);
    std::optional<Seen> first;
    for (int i = 0; i < 4; ++i) {
        INFO(i);
        clip.command();
        REQUIRE(field.becomesActive(false));
        const QList<Seen> windows = clip.windows();
        REQUIRE(windows.size() == 1);
        CHECK_FALSE(windows.first().isInTaskbar);
        CHECK(windows.first().isAbove);
        if (!first)
            first = windows.first();
        CHECK(windows.first().frame == first->frame);
        desktop.press({"esc"});
        REQUIRE(clip.isOpen(false));
        REQUIRE(field.becomesActive());
    }
}

TEST_CASE("Second screen and small screen")
{
    SECTION("the active window is on the second screen of KDE Wayland")
    {
        Desktop desktop(true, {.screens = 2});
        QuickClip clip(desktop, {"alpha"});
        Field field(desktop);
        desktop.kwin->run("const w = workspace.activeWindow; workspace.sendClientToScreen(w, workspace.screens[1]); workspace.activeWindow = w;", "move");
        QTest::qWait(300);
        const QRect second(1024, 0, 1024, 768);
        clip.command();
        REQUIRE(field.becomesActive(false));
        const QList<Seen> windows = clip.windows();
        REQUIRE(windows.size() == 1);
        CHECK((windows.first().frame.center() - second.center()).manhattanLength() <= 2);
    }
    SECTION("the screen is low")
    {
        const bool isWayland = GENERATE(true, false);
        INFO((isWayland ? "KWin" : "X11"));
        const QSize size(800, 480);
        Desktop desktop(isWayland, {.size = size});
        QuickClip clip(desktop, {"alpha"});
        clip.command();
        REQUIRE(clip.isOpen());
        const QRect frame = clip.windows().first().frame;
        INFO(frame.x() << ' ' << frame.y() << ' ' << frame.width() << ' ' << frame.height());
        CHECK(QRect({}, size).contains(frame));
        CHECK(frame.height() > 300);
        CHECK((frame.center() - QRect({}, size).center()).manhattanLength() <= 2);
    }
    SECTION("the screen of a window on X11")
    {
        const QList<QRect> screens{{0, 0, 1920, 1080}, {1920, 0, 2560, 1440}};
        CHECK(app::QuickPlace::screenOf({100, 100, 500, 500}, screens) == 0);
        CHECK(app::QuickPlace::screenOf({1800, 100, 500, 500}, screens) == 1);
        CHECK(app::QuickPlace::screenOf({-3000, 100, 500, 500}, screens) == -1);
    }
}

TEST_CASE("Keyboard returns to the program")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    QuickClip clip(desktop, {"alpha", "beta"});
    Field field(desktop);
    for (const char* key : {"esc", "enter"}) {
        INFO(key);
        clip.command();
        REQUIRE(field.becomesActive(false));
        desktop.press({key});
        REQUIRE(field.becomesActive());
        CHECK(clip.windows().isEmpty());
        if (isWayland && key == std::string_view("enter"))
            REQUIRE(field.gets("xbeta")); // Clip has pasted it
        desktop.press({"x"});
    }
    CHECK(field.gets(isWayland ? "xbetax" : "xx"));
    CHECK(field.enters() == 0);
    // Tab: the main window comes instead, with the keyboard, also when the command came with a token that is no longer good.
    clip.environment.insert("XDG_ACTIVATION_TOKEN", "from-long-ago");
    clip.command();
    REQUIRE(field.becomesActive(false));
    desktop.press({"a", "l", "tab"});
    REQUIRE(eventually([&] {
        const QList<Seen> windows = clip.windows();
        return windows.size() == 1 && windows.first().isInTaskbar && windows.first().isActive;
    }));
}

TEST_CASE("Key held after the choice")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    QuickClip clip(desktop, {"alpha", "beta"});
    Field field(desktop);
    clip.command();
    REQUIRE(field.becomesActive(false));
    OtherProgram keys(CLIP_KEYS, isWayland ? QStringList{"down:enter", "wait:2000", "up:enter"}
                                           : QStringList{"--x11", "down:enter", "wait:800", "repeat:enter", "wait:1200", "up:enter"});
    QTest::qWait(1'200);
    CHECK_FALSE(field.isActive());
    CHECK(clip.windows().size() == 1);
    REQUIRE(keys.wait() == 0);
    REQUIRE(field.becomesActive());
    QTest::qWait(300);
    CHECK(field.enters() == 0);
    CHECK(field.text().isEmpty());
    desktop.press({"ctrl+v"});
    CHECK(field.gets("beta"));
}

TEST_CASE("Test keys arrive")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    const Desktop desktop(isWayland, {.hasShortcuts = true});
    if (isWayland)
        CHECK(eventually([] { return QDBusConnection::sessionBus().interface()->isServiceRegistered("org.kde.kglobalaccel").value(); }));
    Field field(desktop);
    desktop.press({"a", "shift+b", "down:c", "wait:50", "up:c", "1"});
    CHECK(eventually([&] { return field.text() == u"aBc1"; }));
    CHECK(field.text() == u"aBc1");
}
