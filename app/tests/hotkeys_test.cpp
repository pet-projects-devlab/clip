#include "desktop_fixture.hpp"
#include "hotkeys.hpp"
#include "paste_fixture.hpp"
#include "played_hotkeys.hpp"
#include "program.hpp"
#include "recording_window_fixture.hpp"
#include "settings_file.hpp"

#include <KGlobalAccel>
#include <KGlobalShortcutInfo>

#include <QDBusConnectionInterface>
#include <QElapsedTimer>
#include <QMenu>
#include <QScopeGuard>
#include <QTimer>

#include <algorithm>
#include <csignal>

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
        case Function::Pause: return pause;
        }
        return {};
    }

    HotkeyState quick{defaultHotkey(Function::Quick), false, {}};
    HotkeyState history{defaultHotkey(Function::History), false, {}};
    HotkeyState plain, pause;

private:
    const Kind m_kind;
};

const char* const takenOnPlasma = "Сочетание Ctrl+Alt+V («Быстрая вставка») занято программой «other».";
const char* const takenOnX11 = "Сочетание Ctrl+Alt+V («Быстрая вставка») занято другой программой.";

HotkeyState takenBy(const QString& owner, const QKeySequence& wanted) { return {.isTaken = true, .owner = owner, .wanted = wanted}; }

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
    // The one of the message, which leads to the page of the hotkeys.
    void checkButton()
    {
        CHECK(child<QPushButton>("hotkeyTakenButton")->text() == u"Выбрать другое");
        const QSignalSpy wanted(window.get(), &MainWindow::settingsWanted);
        click("hotkeyTakenButton");
        REQUIRE(wanted.size() == 1);
        CHECK(wanted.first().first().value<SettingsPage>() == SettingsPage::Hotkeys);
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
    test.checkButton();
    CHECK(test.hotkeys->state(Function::History).works == defaultHotkey(Function::History));
}

namespace {

const Combinations defaults{{Function::Quick, defaultHotkey(Function::Quick)}, {Function::History, defaultHotkey(Function::History)},
                            {Function::Plain, {}}, {Function::Pause, {}}};
const Refused ofOther{.isTaken = true, .owner = "other", .ownerFunction = "Other action"};
Refused ofClip(Function function) { return {.isTaken = true, .holder = function}; }

// The part of Clip that talks to Plasma.
class PlasmaTest {
public:
    explicit PlasmaTest(const OwnersOf& owners = ownersInPlasma)
    {
        qputenv("XDG_CONFIG_HOME", m_config.path().toUtf8());
        hotkeys = makePlasmaHotkeys(Wording(Language::Russian), owners);
        qunsetenv("XDG_CONFIG_HOME");
        REQUIRE(eventually([&] { return state(Function::History).works == defaultHotkey(Function::History); }));
    }
    HotkeyState state(Function function) const { return hotkeys->state(function); }
    Refusals changeTo(const Combinations& wanted, int ms = 3'000)
    {
        std::optional<Refusals> result;
        hotkeys->change(wanted, [&](const Refusals& refusals) { result = refusals; });
        REQUIRE(eventually([&] { return result.has_value(); }, ms));
        return *result;
    }

private:
    QTemporaryDir m_config;

public:
    Desktop desktop{true, plasma};
    std::unique_ptr<Hotkeys> hotkeys;
};

// The part of Clip that takes them on X11, with the settings in a file.
class X11Test {
public:
    explicit X11Test(const QByteArray& written = {})
    {
        if (!written.isEmpty())
            file.write(written);
        start(file.path());
    }
    void start(const QString& path)
    {
        m_path = path;
        hotkeys.reset();
        settings = std::make_unique<Settings>(path);
        hotkeys = makeX11Hotkeys(*settings);
        QObject::connect(hotkeys.get(), &Hotkeys::pressed, hotkeys.get(), [this](Function function) { m_pressed << function; });
        QTest::qWait(50);
    }
    // As the next process reads it: Qt answers for the same path from memory.
    void startAgain()
    {
        SettingsFile next;
        next.write(bytesOf(m_path));
        start(next.path());
        std::swap(m_next, next);
    }
    HotkeyState state(Function function) const { return hotkeys->state(function); }
    Refusals changeTo(const Combinations& wanted)
    {
        std::optional<Refusals> result;
        hotkeys->change(wanted, [&](const Refusals& refusals) { result = refusals; });
        REQUIRE(result);
        return *result;
    }
    QList<Function> presses(const QString& keys)
    {
        m_pressed.clear();
        desktop.press({keys});
        QTest::qWait(50);
        return std::exchange(m_pressed, {});
    }

    const Desktop desktop{false};
    const SettingsFile file;
    std::unique_ptr<Settings> settings;
    std::unique_ptr<Hotkeys> hotkeys;

private:
    SettingsFile m_next;
    QString m_path;
    QList<Function> m_pressed;
};

} // namespace

TEST_CASE("Chosen combination is taken at the next login")
{
    Desktop desktop(false);
    const WrittenSettings written("hotkeys/quickKeys", "Meta+B");
    auto other = std::make_unique<OtherProgram>(thisProgram(), QStringList{"--x11-hotkey", "Meta+B"});
    other->waitForOutput();
    REQUIRE(other->output() == "has\n");
    QuickClip clip(desktop, {"alpha"}, written.environment());
    CHECK_FALSE(opens(clip, desktop, "meta+b"));
    CHECK_FALSE(opens(clip, desktop, "ctrl+alt+v"));
    CHECK(opens(clip, desktop, "ctrl+alt+h"));
    clip.end();
    CHECK(written.bytes().contains("quickKeys=Meta+B"));
    // What the main window says at a start with the same settings.
    const SettingsFile file;
    file.write("[hotkeys]\nquickKeys=Meta+B\n");
    Settings settings(file.path());
    {
        WindowWithHotkeys test(makeX11Hotkeys(settings));
        CHECK(test.tells("Сочетание Win+B («Быстрая вставка») занято другой программой."));
        test.checkButton();
    }
    other.reset();
    {
        WindowWithHotkeys test(makeX11Hotkeys(settings));
        CHECK(eventually([&] { return test.hotkeys->state(Function::Quick).works == QKeySequence("Meta+B"); }));
        CHECK_FALSE(test.child("hotkeyTaken")->isVisible());
    }
    clip.start();
    QTest::qWait(500);
    CHECK(opens(clip, desktop, "meta+b"));
    CHECK_FALSE(opens(clip, desktop, "ctrl+alt+v"));
}

TEST_CASE("Kept combination that does not suit")
{
    const QByteArrayList kept{"quickKeys=hello", "historyKeys=Ctrl+C", "plainKeys=\"Meta+A, Meta+B\""};
    X11Test test("[hotkeys]\n" + kept.join('\n') + "\n");
    for (const auto& [function, keys] : defaults.asKeyValueRange())
        CHECK(test.state(function) == HotkeyState{.works = keys, .wanted = keys});
    CHECK(takenText(*test.hotkeys, Wording(Language::Russian)).isEmpty());
    CHECK(test.changeTo({{Function::Pause, QKeySequence("Meta+P")}}).isEmpty());
    for (const QByteArray& line : kept)
        CHECK(bytesOf(test.file.path()).split('\n').contains(line));
    CHECK(bytesOf(test.file.path()).contains("pauseKeys=Meta+P"));
    CHECK(test.changeTo({{Function::History, QKeySequence("Meta+H")}}).isEmpty());
    CHECK(bytesOf(test.file.path()).contains("quickKeys=hello\n"));
    CHECK_FALSE(bytesOf(test.file.path()).contains("Ctrl+C"));
}

TEST_CASE("Signs in kept combinations")
{
    X11Test test;
    const std::pair<const char*, const char*> signs[]{{"`", "grave"}, {"-", "minus"}, {"=", "equal"}, {"[", "bracketleft"}, {"]", "bracketright"},
                                                      {"\\", "backslash"}, {";", "semicolon"}, {"'", "apostrophe"}, {",", "comma"}, {".", "dot"}, {"/", "slash"}};
    for (const auto& [sign, name] : signs) {
        INFO(sign);
        const QKeySequence keys(QString("Meta+") + sign);
        CHECK(test.changeTo({{Function::Quick, keys}}).isEmpty());
        test.startAgain();
        CHECK(test.state(Function::Quick) == HotkeyState{.works = keys, .wanted = keys});
        CHECK(test.presses(QString("meta+") + name) == QList{Function::Quick});
    }
}

namespace {

constexpr std::pair<const char*, const char*> navigation[]{{"Ins", "insert"}, {"Del", "delete"}, {"Home", "home"}, {"End", "end"}, {"PgUp", "pageup"}, {"PgDown", "pagedown"}};
constexpr std::pair<const char*, const char*> withWin[]{{"Meta+", "meta+"}, {"Meta+Shift+", "meta+shift+"}, {"Meta+Ctrl+", "meta+ctrl+"}, {"Meta+Alt+", "meta+alt+"}};
constexpr Function all[]{Function::Quick, Function::History, Function::Plain, Function::Pause};

} // namespace

TEST_CASE("Navigation keys as hotkeys")
{
    std::size_t turn = 0;
    SECTION("on X11")
    {
        X11Test test;
        const auto restore = qScopeGuard([] { setKeymap({"-layout", "us"}); });
        for (const auto& [held, pressed] : withWin) {
            for (const auto& [key, name] : navigation) {
                INFO(held << key);
                const Function function = all[turn++ % 4];
                const QKeySequence keys(QString(held) + key);
                CHECK(test.changeTo({{function, keys}}).isEmpty());
                CHECK(test.presses(QString(pressed) + name) == QList{function});
                test.startAgain();
                CHECK(test.state(function) == HotkeyState{.works = keys, .wanted = keys});
                CHECK(test.presses(QString(pressed) + name) == QList{function});
            }
        }
        CHECK(test.changeTo({{Function::Quick, QKeySequence("Meta+Ins")}}).isEmpty());
        setKeymap({"-layout", "ru"});
        CHECK(test.presses("meta+insert") == QList{Function::Quick});
        CHECK(test.presses("meta+kp0").isEmpty());
    }
    SECTION("on KDE Wayland")
    {
        PlasmaTest test;
        QSignalSpy pressed(test.hotkeys.get(), &Hotkeys::pressed);
        QStringList taken;
        for (const auto& [held, tokens] : withWin) {
            for (const auto& [key, name] : navigation) {
                INFO(held << key);
                const Function function = all[turn++ % 4];
                const QKeySequence keys(QString(held) + key);
                if (!ownersOf(keys).isEmpty()) {
                    taken << QString(held) + key;
                    CHECK(test.changeTo({{function, keys}}).value(function).owner == u"KWin");
                    continue;
                }
                CHECK(test.changeTo({{function, keys}}).isEmpty());
                CHECK(test.state(function) == HotkeyState{.works = keys, .wanted = keys});
                pressed.clear();
                test.desktop.press({QString(tokens) + name});
                CHECK(eventually([&] { return pressed.size() == 1; }, 1'000));
                CHECK(pressed.value(0).value(0).value<Function>() == function);
            }
        }
        CHECK(taken == QStringList{"Meta+PgUp", "Meta+PgDown"});
    }
}

TEST_CASE("Navigation key that is taken")
{
    const QKeySequence keys("Meta+PgUp");
    SECTION("on X11, also when it is kept")
    {
        OtherProgram program(thisProgram(), {"--x11-hotkey", "Meta+PgUp"});
        program.waitForOutput();
        REQUIRE(program.output() == "has\n");
        X11Test test("[hotkeys]\nquickKeys=Meta+PgUp\n");
        CHECK(test.state(Function::Quick) == HotkeyState{.isTaken = true, .wanted = keys});
        CHECK(test.changeTo({{Function::Pause, keys}}).value(Function::Pause).isTaken);
        CHECK(test.presses("meta+pageup").isEmpty());
        CHECK(program.output() == "pressed\n");
    }
    SECTION("on KDE Wayland")
    {
        PlasmaTest test;
        const Refused ofKWin{.isTaken = true, .owner = "KWin", .ownerFunction = "Maximize Window"};
        CHECK(test.changeTo({{Function::Quick, keys}}) == Refusals{{Function::Quick, ofKWin}});
        CHECK(ownersOf(keys) == QStringList{"kwin"});
        CHECK(test.state(Function::Quick).works == defaultHotkey(Function::Quick));
    }
}

TEST_CASE("Combinations on X11 with the same key")
{
    X11Test test;
    const QKeySequence quick = defaultHotkey(Function::Quick), history = defaultHotkey(Function::History), win("Meta+V");
    CHECK(test.changeTo({{Function::History, win}}).isEmpty());
    CHECK(test.presses("meta+v") == QList{Function::History});
    CHECK(test.presses("ctrl+alt+v") == QList{Function::Quick});
    for (const QStringList& locks : {QStringList{"capslock"}, QStringList{"numlock"}, QStringList{"capslock", "numlock"}}) {
        INFO(locks.join('+').toStdString());
        test.desktop.press(locks);
        CHECK(test.presses("meta+v") == QList{Function::History});
        CHECK(test.presses("ctrl+alt+v") == QList{Function::Quick});
        test.desktop.press(locks);
    }
    // While the keymap changes, and with one of them given up.
    setKeymap({"-layout", "us", "-variant", "dvorak"});
    CHECK(test.presses("meta+dot") == QList{Function::History});
    CHECK(test.changeTo({{Function::Quick, {}}}).isEmpty());
    CHECK(test.presses("ctrl+alt+dot").isEmpty());
    CHECK(test.presses("meta+dot") == QList{Function::History});
    setKeymap({"-layout", "ru,us"});
    CHECK(test.presses("meta+v") == QList{Function::History});
    CHECK(test.changeTo({{Function::Quick, QKeySequence("Meta+/")}, {Function::Pause, QKeySequence("Meta+.")}}).isEmpty());
    CHECK(test.presses("meta+slash") == QList{Function::Quick});
    CHECK(test.presses("meta+dot") == QList{Function::Pause});
    setKeymap({"-layout", "ru"}); // no such signs, or elsewhere: the places of the English keyboard
    CHECK(test.presses("meta+slash") == QList{Function::Quick});
    CHECK(test.presses("meta+dot") == QList{Function::Pause});
    setKeymap({"-layout", "us"});

    CHECK(test.changeTo(defaults).isEmpty());
    CHECK(test.changeTo({{Function::Quick, history}, {Function::History, quick}}).isEmpty());
    CHECK(test.presses("ctrl+alt+h") == QList{Function::Quick});
    CHECK(test.presses("ctrl+alt+v") == QList{Function::History});
    CHECK(test.changeTo({{Function::Quick, QKeySequence("Meta+F5")}, {Function::History, QKeySequence("Meta+Shift+V")}}).isEmpty());
    CHECK(test.presses("meta+f5") == QList{Function::Quick});
    CHECK(test.presses("meta+shift+v") == QList{Function::History});
    CHECK(test.presses("meta+v").isEmpty());
}

TEST_CASE("Same combination twice in the file")
{
    X11Test test("[hotkeys]\nhistoryKeys=Meta+B\nplainKeys=Meta+B\npauseKeys=Meta+v\n"); // small letters are not read
    const QKeySequence keys("Meta+B");
    CHECK(test.state(Function::History) == HotkeyState{.works = keys, .wanted = keys});
    CHECK(test.state(Function::Plain) == HotkeyState{.isTaken = true, .wanted = keys, .holder = Function::History});
    CHECK(test.state(Function::Pause) == HotkeyState());
    CHECK(test.presses("meta+b") == QList{Function::History});
    CHECK(test.changeTo({{Function::History, {}}}).isEmpty());
    CHECK(test.presses("meta+b") == QList{Function::Plain});
}

TEST_CASE("Both places show the same")
{
    PlasmaTest test;
    QSignalSpy pressed(test.hotkeys.get(), &Hotkeys::pressed);
    const auto acts = [&](const QString& keys) {
        pressed.clear();
        test.desktop.press({keys});
        return eventually([&] { return pressed.size() == 1; }, 1'000);
    };
    const QKeySequence first("Meta+B"), second("Ctrl+Shift+B"); // the page would refuse the second one
    CHECK(test.changeTo({{Function::Quick, first}}).isEmpty());
    CHECK(ownersOf(first) == QStringList{"org.clip.Clip"});
    CHECK(ownersOf(defaultHotkey(Function::Quick)).isEmpty());
    CHECK(test.state(Function::Quick) == HotkeyState{.works = first, .wanted = first});
    CHECK(acts("meta+b"));
    CHECK_FALSE(acts("ctrl+alt+v"));

    QSignalSpy changed(test.hotkeys.get(), &Hotkeys::changed);
    setInPlasma("quick-paste", second);
    CHECK(eventually([&] { return test.state(Function::Quick) == HotkeyState{.works = second, .wanted = second}; }, 1'000));
    CHECK(changed.size() == 1);
    CHECK(acts("ctrl+shift+b"));
    CHECK_FALSE(acts("meta+b"));
    setInPlasma("quick-paste", {});
    CHECK(eventually([&] { return test.state(Function::Quick) == HotkeyState(); }, 1'000));

    // The new functions are in Plasma's settings too, and an empty combination counts as the user's wish after a restart.
    CHECK(test.changeTo({{Function::Pause, first}, {Function::History, {}}}).isEmpty());
    CHECK(acts("meta+b"));
    CHECK(pressed.first().first().value<Function>() == Function::Pause);
    CHECK(test.state(Function::History) == HotkeyState());
    setInPlasma("pause-recording", second);
    CHECK(eventually([&] { return test.state(Function::Pause).works == second; }, 1'000));
}

TEST_CASE("Defaults for all functions")
{
    const QKeySequence quick = defaultHotkey(Function::Quick), history = defaultHotkey(Function::History), pause("Meta+P");
    SECTION("of a played desktop")
    {
        ChangeableHotkeys hotkeys(history, quick);
        hotkeys.has[Function::Pause] = pause;
        CHECK(hotkeys.changeTo(defaults).isEmpty());
        CHECK(hotkeys.has == defaults);
        CHECK(hotkeys.applied == 1);
    }
    SECTION("on Plasma")
    {
        PlasmaTest test;
        CHECK(test.changeTo({{Function::Quick, history}, {Function::History, quick}, {Function::Pause, pause}}).isEmpty());
        CHECK(test.state(Function::Quick).works == history);
        CHECK(test.state(Function::History).works == quick);
        CHECK(test.changeTo(defaults).isEmpty());
        for (const auto& [function, keys] : defaults.asKeyValueRange())
            CHECK(test.state(function) == HotkeyState{.works = keys, .wanted = keys});
        CHECK(ownersOf(pause).isEmpty());
        CHECK(ownersOf(quick) == QStringList{"org.clip.Clip"});
    }
}

TEST_CASE("Default is taken meanwhile")
{
    const QKeySequence quick = defaultHotkey(Function::Quick), history = defaultHotkey(Function::History), other("Meta+B");
    const Refusals expected{{Function::Quick, ofOther}, {Function::History, ofClip(Function::Quick)}};
    SECTION("of a played desktop")
    {
        ChangeableHotkeys hotkeys(history, other);
        hotkeys.denied = {{quick, ofOther}};
        CHECK(hotkeys.changeTo(defaults) == expected);
        CHECK(hotkeys.has.value(Function::Quick) == history);
        CHECK(hotkeys.has.value(Function::History) == other);
        CHECK(hotkeys.refused.isEmpty());
    }
    SECTION("on Plasma")
    {
        PlasmaTest test;
        REQUIRE(test.changeTo({{Function::Quick, history}, {Function::History, other}}).isEmpty());
        OtherProgram program(thisProgram(), {"--plasma-hotkey", "other", "Ctrl+Alt+V"});
        program.waitForOutput();
        REQUIRE(program.output() == "has Ctrl+Alt+V\n");
        CHECK(test.changeTo(defaults) == expected);
        CHECK(test.state(Function::Quick) == HotkeyState{.works = history, .wanted = history});
        CHECK(test.state(Function::History) == HotkeyState{.works = other, .wanted = other});
        CHECK(ownersOf(quick) == QStringList{"other"});
    }
}

TEST_CASE("New combination cannot be set")
{
    const QKeySequence quick = defaultHotkey(Function::Quick), wanted("Meta+B");
    SECTION("not given by a played desktop")
    {
        ChangeableHotkeys hotkeys(quick, defaultHotkey(Function::History));
        hotkeys.denied = {{wanted, Refused()}};
        CHECK(hotkeys.changeTo({{Function::Quick, wanted}}) == Refusals{{Function::Quick, Refused()}});
        CHECK(hotkeys.state(Function::Quick).works == quick);
    }
    SECTION("Plasma does not answer")
    {
        // Stopped as a whole, or only its main thread is busy: then the thread beside it still answers a ping.
        const bool isStopped = GENERATE(true, false);
        INFO((isStopped ? "stopped" : "busy"));
        PlasmaTest test;
        const auto kwin = static_cast<pid_t>(QDBusConnection::sessionBus().interface()->servicePid("org.kde.kglobalaccel").value());
        REQUIRE(kwin > 1);
        if (isStopped)
            REQUIRE(::kill(kwin, SIGSTOP) == 0);
        else
            test.desktop.hang(4'000);
        const auto goOn = qScopeGuard([&] { ::kill(kwin, SIGCONT); });
        QElapsedTimer sinceTick;
        qint64 longestMs = 0;
        QTimer tick;
        QObject::connect(&tick, &QTimer::timeout, &tick, [&] { longestMs = std::max(longestMs, sinceTick.restart()); });
        sinceTick.start();
        tick.start(50);
        const Refusals refusals = test.changeTo({{Function::Quick, wanted}}, 5'000);
        tick.stop();
        CHECK(std::max(longestMs, sinceTick.elapsed()) < 1'500); // it does not stand still meanwhile
        ::kill(kwin, SIGCONT);
        CHECK_FALSE(test.desktop.kwin->isLoaded("nothing")); // answers when it works again
        CHECK(refusals == Refusals{{Function::Quick, Refused()}});
        CHECK(test.state(Function::Quick).works == quick);
        QSignalSpy pressed(test.hotkeys.get(), &Hotkeys::pressed);
        test.desktop.press({"ctrl+alt+v"});
        CHECK(eventually([&] { return pressed.size() == 1; }));
        CHECK(test.changeTo({{Function::Quick, wanted}}).isEmpty());
    }
    SECTION("Plasma says it is free, but does not give it")
    {
        PlasmaTest test([&](const QKeySequence& keys) { return keys == wanted ? QList<HotkeyOwner>() : ownersInPlasma(keys); });
        OtherProgram program(thisProgram(), {"--plasma-hotkey", "other", "Meta+B"});
        program.waitForOutput();
        REQUIRE(program.output() == "has Meta+B\n");
        CHECK(test.changeTo({{Function::Pause, wanted}}) == Refusals{{Function::Pause, Refused()}});
        CHECK(test.state(Function::Pause) == HotkeyState()); // it had none
        CHECK(test.changeTo({{Function::Quick, wanted}}) == Refusals{{Function::Quick, Refused()}});
        CHECK(test.state(Function::Quick) == HotkeyState{.works = quick, .wanted = quick});
        CHECK(ownersOf(quick) == QStringList{"org.clip.Clip"});
        CHECK(ownersOf(wanted) == QStringList{"other"});
    }
}

TEST_CASE("Combination stays while another one is asked for")
{
    const QKeySequence quick = defaultHotkey(Function::Quick), history = defaultHotkey(Function::History), taken("Meta+B"), free("Meta+J");
    QStringList before; // who has the present one while Plasma is asked about the new one
    PlasmaTest test([&](const QKeySequence& keys) {
        if (keys != taken)
            return ownersInPlasma(keys);
        before = ownersOf(quick);
        return QList<HotkeyOwner>{{"other", "other", "Other action"}};
    });
    CHECK(test.changeTo({{Function::Quick, taken}}) == Refusals{{Function::Quick, ofOther}});
    CHECK(before == QStringList{"org.clip.Clip"});
    // Of two only the one that is not refused changes.
    CHECK(test.changeTo({{Function::Quick, taken}, {Function::History, free}}) == Refusals{{Function::Quick, ofOther}});
    CHECK(test.state(Function::Quick) == HotkeyState{.works = quick, .wanted = quick});
    CHECK(test.state(Function::History) == HotkeyState{.works = free, .wanted = free});

    // Another function is changed in Plasma's settings meanwhile.
    std::optional<Refusals> done;
    setInPlasma("history", history); // Clip has not read yet that it was
    test.hotkeys->change({{Function::Pause, QKeySequence("Meta+P")}}, [&](const Refusals& refusals) { done = refusals; });
    CHECK(eventually([&] { return done.has_value(); }));
    CHECK(test.state(Function::History).works == history);
    CHECK(ownersOf(history) == QStringList{"org.clip.Clip"});
}

TEST_CASE("Taken combination is named")
{
    SECTION("on X11")
    {
        X11Test test;
        OtherProgram program(thisProgram(), {"--x11-hotkey", "Meta+B"});
        program.waitForOutput();
        REQUIRE(program.output() == "has\n");
        const HotkeyState quick = test.state(Function::Quick), history = test.state(Function::History);
        CHECK(test.changeTo({{Function::Quick, QKeySequence("Meta+B")}}) == Refusals{{Function::Quick, {.isTaken = true}}});
        CHECK(test.changeTo({{Function::Quick, history.works}}) == Refusals{{Function::Quick, ofClip(Function::History)}});
        CHECK(test.state(Function::Quick) == quick);
        CHECK(test.state(Function::History) == history);
        CHECK(test.presses("meta+b").isEmpty());
        CHECK(program.output() == "pressed\n");
        CHECK(test.presses("ctrl+alt+v") == QList{Function::Quick});
        CHECK(test.presses("ctrl+alt+h") == QList{Function::History});
        return;
    }
    PlasmaTest test;
    OtherProgram program(thisProgram(), {"--plasma-hotkey", "other", "Meta+B"});
    program.waitForOutput();
    const QKeySequence taken("Meta+B"), quick = defaultHotkey(Function::Quick), history = defaultHotkey(Function::History);
    CHECK(test.changeTo({{Function::Quick, taken}}) == Refusals{{Function::Quick, ofOther}});
    CHECK(ownersOf(taken) == QStringList{"other"});
    CHECK(test.changeTo({{Function::Quick, history}}) == Refusals{{Function::Quick, ofClip(Function::History)}});
    CHECK(test.state(Function::Quick) == HotkeyState{.works = quick, .wanted = quick});
    CHECK(test.state(Function::History) == HotkeyState{.works = history, .wanted = history});
}

TEST_CASE("Combination that two programs have")
{
    // Plasma 6.3 gives a combination only once, 6.8 to several.
    const QKeySequence chosen("Meta+B");
    bool isShared = false;
    PlasmaTest test([&](const QKeySequence& keys) {
        QList<HotkeyOwner> owners = ownersInPlasma(keys);
        if (isShared && keys == chosen)
            owners << HotkeyOwner{"other", "Other", "Other action"};
        return owners;
    });
    REQUIRE(test.changeTo({{Function::Quick, chosen}}).isEmpty());
    CHECK(test.state(Function::Quick) == HotkeyState{.works = chosen, .wanted = chosen});
    isShared = true;
    QSignalSpy changed(test.hotkeys.get(), &Hotkeys::changed);
    test.hotkeys->askAgain(); // the page opens
    CHECK(eventually([&] { return changed.size() == 1; }, 1'000)); // Plasma is asked without waiting for it
    CHECK(test.state(Function::Quick) == HotkeyState{.works = chosen, .owner = "Other", .wanted = chosen, .ownerFunction = "Other action"});
    CHECK(takenText(*test.hotkeys, Wording(Language::Russian)).isEmpty());
    test.hotkeys->askAgain();
    QTest::qWait(300);
    CHECK(changed.size() == 1);
}

TEST_CASE("Orders in which combinations are refused")
{
    const QKeySequence a("Meta+A"), b("Meta+B"), c("Meta+C"), d("Meta+D");
    using enum Function;
    struct Row {
        const char* what;
        Combinations wanted;
        QMap<QKeySequence, Refused> denied;
        Refusals refused;
        Combinations result;
    };
    // Quick has A and History has B at the beginning.
    for (const Row& row : {
             Row{"exchange", {{Quick, b}, {History, a}}, {}, {}, {{Quick, b}, {History, a}}},
             Row{"exchange, the first fails", {{Quick, b}, {History, a}}, {{b, Refused()}}, {{Quick, Refused()}, {History, ofClip(Quick)}}, {{Quick, a}, {History, b}}},
             Row{"the second of a chain fails", {{Quick, b}, {History, c}}, {{c, ofOther}}, {{Quick, ofClip(History)}, {History, ofOther}}, {{Quick, a}, {History, b}}},
             Row{"the end of a longer chain fails", {{Quick, b}, {History, c}, {Pause, a}}, {{c, ofOther}},
                 {{Quick, ofClip(History)}, {History, ofOther}, {Pause, ofClip(Quick)}}, {{Quick, a}, {History, b}, {Pause, {}}}},
             Row{"both the same", {{Quick, c}, {History, c}}, {}, {{History, ofClip(Quick)}}, {{Quick, c}, {History, b}}},
             Row{"both the same, and taken", {{Quick, c}, {History, c}}, {{c, ofOther}}, {{Quick, ofOther}, {History, ofClip(Quick)}}, {{Quick, a}, {History, b}}},
             Row{"only one of two", {{Quick, c}, {History, d}}, {{d, ofOther}}, {{History, ofOther}}, {{Quick, c}, {History, b}}},
             Row{"two without any", {{Quick, {}}, {History, {}}}, {}, {}, {{Quick, {}}, {History, {}}}},
         }) {
        INFO(row.what);
        ChangeableHotkeys hotkeys(a, b);
        hotkeys.denied = row.denied;
        CHECK(hotkeys.changeTo(row.wanted) == row.refused);
        for (const auto& [function, keys] : row.result.asKeyValueRange())
            CHECK(hotkeys.has.value(function) == keys);
    }

    // One that is taken since the start does not stand in the way of another function.
    ChangeableHotkeys hotkeys(a, b);
    hotkeys.denied = {{a, ofOther}};
    hotkeys.refused = {{Quick, ofOther}};
    CHECK(hotkeys.changeTo({{History, c}}).isEmpty());
    CHECK(hotkeys.state(Quick).isTaken);
    CHECK(hotkeys.changeTo({{Quick, a}}) == Refusals{{Quick, ofOther}});
}

TEST_CASE("Second change waits for the first")
{
    ChangeableHotkeys hotkeys(defaultHotkey(Function::Quick), defaultHotkey(Function::History));
    hotkeys.late = [] {};
    QStringList said;
    const QKeySequence first("Meta+A"), second("Meta+B");
    hotkeys.change({{Function::Quick, first}}, [&](const Refusals&) {
        said << "first";
        hotkeys.change({{Function::Quick, {}}}, [&](const Refusals&) { said << "third"; });
    });
    hotkeys.change({{Function::Quick, second}}, [&](const Refusals&) { said << "second"; });
    for (int expected = 1; expected <= 3; ++expected) {
        CHECK(hotkeys.applied == expected);
        CHECK(said.size() == expected - 1);
        std::exchange(*hotkeys.late, {})();
    }
    CHECK(said == QStringList{"first", "second", "third"});
    CHECK(hotkeys.has.value(Function::Quick).isEmpty());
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
    const SettingsFile file;
    Settings settings(file.path());
    WindowWithHotkeys test(makeX11Hotkeys(settings));
    CHECK(test.tells(takenOnX11));
    test.checkButton();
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
    hotkeys.quick = takenBy("other", defaultHotkey(Function::Quick));
    WindowWithHotkeys test(std::move(played));
    CHECK(test.tells(takenOnPlasma));
    for (const bool dark : {true, false}) {
        test.scheme.set(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
        CHECK(test.child("hotkeyTaken")->palette().color(QPalette::WindowText) == coloursOf(dark).later);
    }
    hotkeys.history = takenBy("R&D <b>tools</b>", QKeySequence("Meta+B"));
    hotkeys.plain = takenBy({}, QKeySequence("Meta+Shift+V"));
    hotkeys.pause = {.isTaken = true, .wanted = QKeySequence("Meta+B"), .holder = Function::History};
    emit hotkeys.changed();
    CHECK(test.tells(QString(takenOnPlasma) + "\nСочетание Win+B («Открыть всю историю») занято программой «R&D <b>tools</b>»."
                                              "\nСочетание Win+Shift+V («Вставить без оформления») занято другой программой."
                                              "\nСочетание Win+B («Приостановить или возобновить запись») занято: в Clip это «Открыть всю историю»."));
    test.click("hotkeyTakenDismiss");
    CHECK_FALSE(test.child("hotkeyTaken")->isVisible());
    test.window->close();
    emit hotkeys.changed();
    test.window->showFresh();
    REQUIRE(test.settled());
    CHECK_FALSE(test.child("hotkeyTaken")->isVisible());
}

namespace {

// The whole Clip in this process, on X11, with these settings.
class ClipHere {
public:
    explicit ClipHere(const QByteArray& written, const QString& platform = {})
    {
        qputenv("XDG_RUNTIME_DIR", m_runtime.path().toUtf8());
        if (!written.isEmpty())
            settings.write(written);
        Recording::Settings recording;
        recording.recorder = QStringLiteral(CLIP_RECORDER);
        recording.platform = platform;
        recording.adoptMs = 0;
        prepare(m_file, [](HistoryStore& store) { REQUIRE(store.add(textCopy("a", 1))); });
        app = std::make_unique<ClipApp>(m_file.path(), Language::Russian, recording, settings.path());
        REQUIRE(app->start() == ClipApp::Start::Running);
        REQUIRE(eventually([&] { return app->window().isUpToDate() && app->window().isActiveWindow(); }, 10'000));
    }
    // A recorder that connects later finds no Clip and holds the output of this program until it gives up.
    ~ClipHere() { (void)eventually([&] { return app->recording().recorderPid() > 0; }, 10'000); }
    QStringList told() const
    {
        QStringList result;
        for (const PlayedNotifications::Told& one : notifications.told)
            result << one.title;
        return result;
    }

    const Desktop desktop{false};
    const SettingsFile settings;
    const PlayedNotifications notifications;

private:
    const QTemporaryDir m_runtime;
    const HistoryFile m_file;

public:
    std::unique_ptr<ClipApp> app;
};

const char* const pauseSet = "[hotkeys]\npauseKeys=Meta+Ctrl+J\n";

} // namespace

TEST_CASE("Message goes when another one is chosen")
{
    OtherProgram other(thisProgram(), {"--x11-hotkey"});
    other.waitForOutput();
    REQUIRE(other.output() == "has\n");
    const ClipHere test({});
    MainWindow& window = test.app->window();
    const auto* message = window.findChild<QLabel*>("hotkeyTaken");
    REQUIRE(eventually([&] { return message->isVisible(); }));
    window.findChild<QPushButton*>("hotkeyTakenButton")->click();
    REQUIRE(eventually([&] { return test.app->settingsWindow() && test.app->settingsWindow()->isActiveWindow(); }));
    auto* field = test.app->settingsWindow()->findChild<QPushButton*>("quickKeys");
    REQUIRE(field);
    CHECK(field->isVisible());
    QTest::mouseClick(field, Qt::LeftButton);
    test.desktop.press({"meta+b"});
    CHECK(eventually([&] { return field->text() == u"Win+B"; }));
    CHECK_FALSE(message->isVisible());
    test.app->settingsWindow()->close();
    test.desktop.press({"meta+b"});
    CHECK(eventually([&] { return std::ranges::any_of(QApplication::topLevelWidgets(), [](const QWidget* one) { return one->isVisible() && one->inherits("clip::app::QuickWindow"); }); }));
}

TEST_CASE("Pause by a hotkey")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland, plasma);
    const WrittenSettings written("hotkeys/pauseKeys", "Meta+Ctrl+J"); // Plasma does not look there
    PastingClip test(desktop, {"alpha"}, {}, written.environment());
    if (isWayland)
        setInPlasma("pause-recording", QKeySequence("Meta+Ctrl+J"));
    const Field field(desktop);
    desktop.press({"meta+ctrl+j"});
    CHECK(test.tells("Запись приостановлена"));
    {
        const Offering offer({"--text", "while paused"});
        QTest::qWait(1'000);
    }
    desktop.press({"meta+ctrl+j"});
    CHECK(eventually([&] { return test.told() == QStringList{"Запись приостановлена", "Запись возобновлена"}; }));
    CHECK(test.notifications.told.last().replaced == 1);
    CHECK(test.clip.records("after it"));
    CHECK(test.clip.has({"after it", "alpha"}));
}

TEST_CASE("Hotkey ends a pause with an end")
{
    const ClipHere test(pauseSet);
    Recording& recording = test.app->recording();
    REQUIRE(eventually([&] { return recording.state() == Recording::State::On; }));
    recording.pauseFor(std::chrono::minutes(5));
    REQUIRE(recording.pausedUntil());
    test.desktop.press({"meta+ctrl+j"});
    CHECK(eventually([&] { return recording.state() == Recording::State::On; }));
    CHECK_FALSE(recording.pausedUntil());
    CHECK(eventually([&] { return test.told() == QStringList{"Запись возобновлена"}; }));
}

TEST_CASE("Pause by a hotkey when nothing can be recorded")
{
    SECTION("the desktop is not supported")
    {
        const ClipHere test(pauseSet, "offscreen");
        REQUIRE(eventually([&] { return test.app->recording().state() == Recording::State::Unsupported; }, 10'000));
        test.desktop.press({"meta+ctrl+j"});
        CHECK(eventually([&] { return test.told() == QStringList{"Запись на этом рабочем столе не поддерживается"}; }));
        CHECK_FALSE(test.app->recording().isPaused());
    }
    SECTION("the disk is full")
    {
        const ClipHere test(pauseSet);
        REQUIRE(eventually([&] { return test.app->recording().state() == Recording::State::On; }));
        test.app->service().failNext(StoreError::DiskFull, 1'000);
        const Offering offer({"--text", "x"});
        REQUIRE(eventually([&] { return test.app->recording().state() == Recording::State::NotWorking; }, 10'000));
        test.desktop.press({"meta+ctrl+j"});
        CHECK(eventually([&] { return test.told() == QStringList{"Запись приостановлена"}; }));
        CHECK(test.app->recording().isPaused());
        test.desktop.press({"meta+ctrl+j"});
        REQUIRE(eventually([&] { return test.told().size() == 2; }));
        CHECK(test.told().last() == u"Запись не работает: на диске нет места");
        test.app->service().failNext(StoreError::DiskFull, 0);
    }
}

TEST_CASE("Longest message about a combination fits into the smallest window")
{
    for (const Language language : {Language::Russian, Language::English}) {
        auto played = std::make_unique<PlayedHotkeys>(Hotkeys::Kind::Plasma);
        const QString owner = "A program with an unusually long name for its settings";
        played->quick = played->history = played->plain = played->pause = takenBy(owner, QKeySequence("Meta+Ctrl+Alt+M"));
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

TEST_CASE("Combination entered in the settings of Clip")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland, plasma);
    QuickClip clip(desktop, {"alpha"});
    const auto beginEntering = [&](const QStringList& toField = {"tab", "tab", "tab"}) {
        clip.command({"--settings"});
        REQUIRE(eventually([&] { return clip.windows().size() == 1 && clip.windows().first().isActive; }));
        desktop.press(QStringList{"tab", "tab", "space"} + toField + QStringList{"space"}); // the page, then its first field
    };
    beginEntering();
    desktop.press({"meta+b"});
    desktop.press({"esc"});
    REQUIRE(clip.isOpen(false));
    for (const char* when : {"at once", "after a restart"}) {
        INFO(when);
        CHECK(opens(clip, desktop, "meta+b"));
        CHECK_FALSE(opens(clip, desktop, "ctrl+alt+v"));
        CHECK(opens(clip, desktop, "ctrl+alt+h"));
        clip.end();
        clip.start();
    }
    // It is killed while one is entered.
    beginEntering({"tab", "tab", "tab", "tab"}); // past the button for the default
    desktop.press({"ctrl+alt+h"});
    QTest::qWait(300);
    CHECK(clip.windows().size() == 1);
    clip.end();
    clip.start();
    CHECK(opens(clip, desktop, "meta+b"));
    CHECK(opens(clip, desktop, "ctrl+alt+h"));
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
    SECTION("on X11")
    {
        X11Test page;
        CHECK(page.state(Function::Plain) == HotkeyState());
        CHECK(page.changeTo({{Function::Plain, QKeySequence("Meta+Shift+V")}}).isEmpty());
        const QString written = page.settings->hotkey(Function::Plain).toString();
        page.hotkeys.reset(); // the real one takes it
        const WrittenSettings settings("hotkeys/plainKeys", written);
        Desktop desktop(false);
        PastingClip test(desktop, {}, {}, settings.environment());
        PasteTarget target(desktop);
        const Offering offer({"--text", "bold words", "--html", "<b>bold words</b>"});
        desktop.press({"meta+shift+v"});
        CHECK(target.gets("bold words"));
        CHECK(target.count("<b>bold words</b>") == 0);
        return;
    }
    Desktop desktop(true, plasma);
    const QKeySequence keys("Meta+Shift+V");
    {
        const QTemporaryDir config;
        qputenv("XDG_CONFIG_HOME", config.path().toUtf8());
        WindowWithHotkeys test(makePlasmaHotkeys(Wording(Language::Russian)));
        qunsetenv("XDG_CONFIG_HOME");
        REQUIRE(eventually([&] { return !test.hotkeys->state(Function::History).works.isEmpty(); }));
        CHECK(test.hotkeys->state(Function::Plain) == HotkeyState());
        CHECK_FALSE(test.child("hotkeyTaken")->isVisible());
        setInPlasma("paste-plain", keys);
        CHECK(eventually([&] { return test.hotkeys->state(Function::Plain).works == keys; }));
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
    const auto silent = makePlasmaHotkeys(Wording(Language::Russian));
    CHECK_FALSE(silent->canBeSet()); // until Plasma has told what is set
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
