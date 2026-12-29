#include "paste_fixture.hpp"
#include "paste_x11.hpp"
#include "pictures.hpp"
#include "played_paste.hpp"
#include "quick_fixture.hpp"

#include <catch2/generators/catch_generators.hpp>

#include <QClipboard>
#include <QElapsedTimer>

#include <csignal>

using namespace clip;
using namespace clip::test;

TEST_CASE("Test target takes a paste")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    const QByteArrayList pressed{"down 37", "down 55", "up 55", "up 37"};
    SECTION("a text")
    {
        const Offering offer({"--text", "alpha"});
        PasteTarget target(desktop);
        desktop.press({"ctrl+v"});
        CHECK(target.gets("alpha"));
        CHECK(eventually([&] { return target.keys() == pressed; }));
        target.forget();
        desktop.press({"v"});
        CHECK(eventually([&] { return target.keys().size() == 2; }));
        CHECK(target.pasted().isEmpty());
    }
    SECTION("in an X11 program under KWin")
    {
        if (!isWayland)
            return;
        PasteTarget target(desktop, {"--class", "XTerm"}, PasteTarget::X11InKWin); // first, because Xwayland starts with it
        const Offering offer({"--text", "alpha"});
        // KWin hands the clipboard over to X11 when an X11 window becomes active after a copy.
        const PasteTarget other(desktop, {"--desktop-file", "org.example.other"});
        target.activate();
        REQUIRE(target.becomesActive());
        QTest::qWait(300);
        desktop.press({"ctrl+v"});
        CHECK(target.gets("alpha"));
    }
    SECTION("with the keys of a terminal")
    {
        const Offering offer({"--text", "alpha"});
        const auto [option, right, wrong] = GENERATE(table<QString, QString, QString>({
            {"--terminal", "ctrl+shift+v", "ctrl+v"}, {"--insert", "ctrl+shift+insert", "ctrl+shift+v"}}));
        PasteTarget target(desktop, {option});
        desktop.press({wrong});
        QTest::qWait(300);
        CHECK(target.pasted().isEmpty());
        desktop.press({right});
        CHECK(target.gets("alpha"));
    }
    SECTION("only what it takes")
    {
        const Offering offer({"--format", "text/plain=alpha", "--png", "20x10", "--files", "file:///tmp/one"});
        const auto [takes, format] = GENERATE(table<QString, QByteArray>({
            {"text", "text/plain"}, {"picture", "image/png"}, {"files", "text/uri-list"}, {"nothing", ""}}));
        PasteTarget target(desktop, {"--takes", takes});
        desktop.press({"ctrl+v"});
        REQUIRE(eventually([&] { return target.keys() == pressed; }));
        QTest::qWait(300);
        CHECK(target.pasted().size() == (format.isEmpty() ? 0 : 1));
        CHECK(target.pasted().value(0).startsWith(format));
    }
    SECTION("frozen, and slow")
    {
        const Offering offer({"--png", "20x10", "--size", "5"});
        const QString option = GENERATE(as<QString>(), "--freeze", "--slow");
        if (option == "--slow" && !isWayland)
            return; // there the owner does not wait for a slow reader
        PasteTarget target(desktop, {option, "1000", "--takes", "picture"});
        QElapsedTimer clock;
        clock.start();
        desktop.press({"ctrl+v"});
        REQUIRE(eventually([&] { return target.pasted().size() == 1; }, 10'000));
        CHECK(clock.elapsed() >= 1'000);
        CHECK(target.pasted().first().startsWith("image/png " + QByteArray::number(5 * 1024 * 1024)));
    }
    SECTION("protected")
    {
        PasteTarget open(desktop);
        PasteTarget closed(desktop, {"--protected"});
        const auto files = [](const PasteTarget& target) { return QDir(QStringLiteral("/proc/%1/fd").arg(target.pid())).entryList(QDir::Files | QDir::System); };
        CHECK_FALSE(files(open).isEmpty());
        CHECK(files(closed).isEmpty());
    }
    SECTION("greedy")
    {
        PasteTarget greedy(desktop, {"--greedy"});
        const Offering offer({"--text", "alpha"});
        REQUIRE(greedy.gets("alpha"));
        const int before = greedy.count("alpha");
        ::kill(static_cast<pid_t>(greedy.pid()), SIGUSR1);
        CHECK(eventually([&] { return greedy.count("alpha") > before; }));
    }
    SECTION("two windows")
    {
        PasteTarget target(desktop, {"--desktop-file", "org.example.other"});
        OtherProgram two(QStringLiteral(CLIP_TARGET), {"--windows", "2"});
        QByteArray said;
        // On X11 one window can say that it is active before the other one says that it no longer is.
        const auto isActive = [&](const QByteArray& number) {
            said += two.output();
            return said.lastIndexOf(number + ":active\n") > said.lastIndexOf(number + ":inactive\n");
        };
        REQUIRE(eventually([&] { return isActive("1") || isActive("2"); }));
        QTest::qWait(500); // until both are there
        for (const char* number : {"1", "2", "1"}) {
            desktop.activate(two.pid(), QByteArray("Secret title ") + number);
            const bool hasSwitched = eventually([&] { return isActive(number); });
            INFO(said.toStdString());
            CHECK(hasSwitched);
        }
        target.activate();
        CHECK(target.becomesActive());
    }
}

namespace {

const QString copiedPressCtrlV = QStringLiteral("Скопировано. Нажмите Ctrl+V");
const QByteArrayList ctrlV{"down 37", "down 55", "up 55", "up 37"};

QString escaped(const QByteArray& bytes)
{
    QString result;
    for (const char byte : bytes)
        result += "\\x" + QString::fromLatin1(QByteArray(1, byte).toHex());
    return result;
}

void pastesEverything(Desktop& desktop)
{
    PastingClip test(desktop, {"plain words"});
    const QByteArray html = "<b>bold words</b>", picture = pngOf({20, 10}), files = "file:///tmp/one\r\nfile:///tmp/two\r\n";
    int entries = 1;
    for (const QStringList& copy : {QStringList{"--text", "bold words", "--html", html}, QStringList{"--format", "image/png=" + escaped(picture)},
                                    QStringList{"--files", "file:///tmp/one", "file:///tmp/two"}}) {
        const Offering offer(copy);
        REQUIRE(eventually([&, wanted = ++entries] { return test.clip.titles().size() == wanted; }));
    }
    PasteTarget target(desktop);
    // The files are the newest entry and stay so: a choice moves nothing.
    for (const auto& [key, content] : {std::pair("alt+4", QByteArray("plain words")), std::pair("alt+3", html), std::pair("alt+2", picture),
                                       std::pair("alt+1", files)}) {
        INFO(key);
        target.forget();
        test.choose(target, {key});
        CHECK(target.gets(content));
        CHECK(target.becomesActive());
        CHECK(eventually([&] { return target.keys().contains("up 37"); }));
        CHECK(target.keys().count("down 55") == 1);
        QTest::qWait(1'200); // longer than the wait for the proof
        CHECK(test.told().isEmpty());
    }
    CHECK_FALSE(test.errors().contains("Secret title"));
    CHECK(test.clip.titles().size() == 4);
}

} // namespace

TEST_CASE("Paste on KDE Wayland")
{
    Desktop desktop(true);
    pastesEverything(desktop);
    PastingClip test(desktop, {"for the other kind"});
    PasteTarget target(desktop, {"--class", "Example"}, PasteTarget::X11InKWin);
    test.choose(target);
    CHECK(target.gets("for the other kind"));
    CHECK(eventually([&] { return target.keys().contains("up 37"); }));
    CHECK(target.keys().count("down 55") == 1);
    QTest::qWait(1'200);
    CHECK(test.told().isEmpty());
}

TEST_CASE("No window to paste into")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    PastingClip test(desktop, {"alpha"});
    std::unique_ptr<PasteTarget> target;
    SECTION("the empty desktop") {}
    SECTION("the main window of Clip")
    {
        test.clip.command({});
        REQUIRE(test.clip.isOpen());
        QTest::qWait(500);
    }
    SECTION("a window of Plasma") { target = std::make_unique<PasteTarget>(desktop, QStringList{"--desktop-file", "org.kde.plasmashell"}); }
    SECTION("a dialog for a password")
    {
        target = std::make_unique<PasteTarget>(desktop, QStringList{"--desktop-file", "org.kde.polkit-kde-authentication-agent-1"});
    }
    const qsizetype before = test.clip.windows().size();
    test.clip.command();
    REQUIRE(eventually([&] { return test.clip.windows().size() == before + 1; }));
    QTest::qWait(300);
    desktop.press({"enter"});
    CHECK(test.tells(copiedPressCtrlV));
    QTest::qWait(300);
    if (target)
        CHECK(target->keys().isEmpty());
    CHECK(pasted().value("text/plain") == "alpha");
}

TEST_CASE("Target closes during the choice")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    PastingClip test(desktop, {"alpha"});
    PasteTarget other(desktop, {"--desktop-file", "org.example.other"});
    PasteTarget target(desktop);
    test.clip.command();
    REQUIRE(target.becomesActive(false));
    target.write("close\n");
    REQUIRE(eventually([&] { return target.lines().contains("closed"); }));
    other.forget();
    desktop.press({"enter"});
    CHECK(test.tells(copiedPressCtrlV));
    CHECK(other.keys().isEmpty());
}

TEST_CASE("Terminals get their own keys")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    PastingClip test(desktop, {"alpha"});
    const QString folder = test.clip.environment.value("XDG_DATA_HOME") + "/applications";
    REQUIRE(QDir().mkpath(folder));
    QFile entry(folder + "/org.example.terminal.desktop");
    REQUIRE(entry.open(QIODevice::WriteOnly));
    entry.write("[Desktop Entry]\nType=Application\nName=Terminal\nCategories=System;TerminalEmulator;\n");
    entry.close();
    SECTION("by its category")
    {
        PasteTarget target(desktop, {"--desktop-file", "org.example.terminal", "--terminal"});
        test.clip.command(); // from now on the new entry is known
        REQUIRE(target.becomesActive(false));
        desktop.press({"esc"});
        REQUIRE(target.becomesActive());
        QTest::qWait(500);
        target.forget();
        test.choose(target);
        CHECK(target.gets("alpha"));
        CHECK(eventually([&] { return target.keys() == QByteArrayList{"down 37", "down 62", "down 55", "up 55", "up 62", "up 37"}; }));
    }
    SECTION("Ptyxis")
    {
        PasteTarget target(desktop, {"--desktop-file", "org.gnome.Ptyxis", "--insert"});
        test.choose(target);
        CHECK(target.gets("alpha"));
        CHECK(eventually([&] { return target.keys() == QByteArrayList{"down 37", "down 62", "down 118", "up 118", "up 62", "up 37"}; }));
    }
    SECTION("XTerm")
    {
        PasteTarget target(desktop, {"--class", "XTerm"}, isWayland ? PasteTarget::X11InKWin : PasteTarget::OfDesktop);
        test.choose(target);
        CHECK(test.tells("Скопировано. Вставьте командой самой программы"));
        CHECK(target.keys().isEmpty());
    }
}

TEST_CASE("Another window takes the keyboard")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    const bool isEarly = GENERATE(true, false);
    PastingClip test(desktop, {"alpha"}, "paste-settle=600");
    PasteTarget other(desktop, {"--desktop-file", "org.example.other"});
    PasteTarget target(desktop);
    if (isEarly) {
        test.clip.command();
        REQUIRE(target.becomesActive(false));
        OtherProgram held(CLIP_KEYS, QStringList(isWayland ? 0 : 1, "--x11") + QStringList{"down:enter", "wait:700", "up:enter"}); // the choice waits for the release
        QTest::qWait(200);
        other.activate();
        REQUIRE(other.becomesActive());
        REQUIRE(held.wait() == 0);
    } else {
        test.choose(target);
        REQUIRE(target.becomesActive()); // the first check follows at once, the second one later
        QTest::qWait(200);
        other.activate();
    }
    CHECK(test.tells(copiedPressCtrlV));
    CHECK(other.isActive());
    for (PasteTarget* one : {&target, &other}) {
        CHECK(one->pasted().isEmpty());
        CHECK_FALSE(one->keys().contains("down 55"));
    }
}

TEST_CASE("Another program copies in between")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    PastingClip test(desktop, {"alpha"}, "paste-settle=600");
    PasteTarget target(desktop);
    test.choose(target);
    REQUIRE(target.becomesActive());
    const Offering offer({"--text", "somebody else's"});
    CHECK(test.tells("Не вставлено: буфер обмена изменила другая программа"));
    CHECK(target.keys().isEmpty());
}

TEST_CASE("Paste goes to the window used")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    PasteTarget first(desktop, {"--desktop-file", "org.example.other"}); // there before Clip
    OtherProgram two(QStringLiteral(CLIP_TARGET), {"--windows", "2"});
    QByteArray said;
    const auto has = [&](const QByteArray& line) {
        said += two.output();
        return said.contains(line);
    };
    REQUIRE(eventually([&] { return has("1:active\n") || has("2:active\n"); }));
    PastingClip test(desktop, {"alpha"});
    for (const QByteArray number : {"1", "2"}) {
        INFO(number.toStdString());
        desktop.activate(two.pid(), "Secret title " + number);
        QTest::qWait(500);
        (void)has({});
        said.clear();
        test.clip.command();
        REQUIRE(eventually([&] { return has(number + ":inactive\n"); }));
        desktop.press({"enter"});
        CHECK(eventually([&] { return has(number + ":pasted "); }));
        QTest::qWait(300);
        CHECK_FALSE(has((number == "1" ? "2" : "1") + QByteArray(":pasted ")));
    }
    first.activate();
    REQUIRE(first.becomesActive());
    test.choose(first);
    CHECK(first.gets("alpha"));
}

TEST_CASE("Locks are no keys that are held")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    PastingClip test(desktop, {"alpha"});
    PasteTarget target(desktop);
    desktop.press({"capslock", "numlock"});
    test.choose(target);
    CHECK(target.gets("alpha"));
    desktop.press({"capslock", "numlock"}); // off again for the tests that follow on this display
    CHECK(test.told().isEmpty());
}

TEST_CASE("Target ignores the paste or takes it late")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    PastingClip test(desktop, {"alpha"});
    SECTION("ignores")
    {
        PasteTarget target(desktop, {"--takes", "nothing"});
        test.choose(target);
        CHECK(test.tells(copiedPressCtrlV));
        QTest::qWait(1'500);
        CHECK(target.keys() == ctrlV); // never a second time
        CHECK(test.notifications.withdrawn.isEmpty());
        CHECK(pasted().value("text/plain") == "alpha");
    }
    SECTION("late")
    {
        PasteTarget target(desktop, {"--freeze", "2500", "--takes", "text"});
        test.choose(target);
        CHECK(test.tells(copiedPressCtrlV));
        CHECK(target.gets("alpha", 10'000));
        CHECK(eventually([&] { return test.notifications.withdrawn.size() == 1; }));
        QTest::qWait(300);
        CHECK(target.pasted().size() == 1);
    }
}

TEST_CASE("Another program asks for the data")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    PastingClip test(desktop, {"alpha"});
    PasteTarget greedy(desktop, {"--greedy"});
    PasteTarget target(desktop, {"--takes", "nothing"});
    test.choose(target);
    REQUIRE(eventually([&] { return target.keys().contains("down 55"); }));
    const int before = greedy.count("alpha");
    ::kill(static_cast<pid_t>(greedy.pid()), SIGUSR1);
    CHECK(eventually([&] { return greedy.count("alpha") > before; }));
    CHECK(test.tells(copiedPressCtrlV));
}

TEST_CASE("Asking program cannot be found")
{
    Desktop desktop(true);
    PastingClip test(desktop, {"alpha"});
    PasteTarget target(desktop, {"--protected"});
    test.choose(target);
    CHECK(target.gets("alpha"));
    QTest::qWait(1'500);
    CHECK(test.told().isEmpty());
    CHECK(test.errors().count("clip: paste into org.example.target: the asking program could not be found\n") == 1);
    CHECK_FALSE(test.errors().contains("Secret title"));
}

TEST_CASE("Search for the asking program holds nothing up")
{
    Desktop desktop(true);
    PastingClip test(desktop, {"alpha"}, "reader-lookup=10000");
    PasteTarget target(desktop, {"--takes", "text"});
    test.choose(target);
    REQUIRE(eventually([&] { return target.keys().contains("down 55"); }));
    CHECK(target.gets("alpha", 50)); // it asks right after it has said so
}

TEST_CASE("Large picture is pasted")
{
    Desktop desktop(true);
    PastingClip test(desktop, {});
    const QByteArray picture = pngOf({20, 10});
    {
        const Offering offer({"--format", "image/png=" + escaped(picture), "--size", "60"});
        REQUIRE(eventually([&] { return test.clip.titles().size() == 1; }, 30'000));
    }
    const PasteTarget greedy(desktop, {"--greedy"});
    PasteTarget target(desktop, {"--takes", "picture"});
    test.choose(target);
    const bool arrived = eventually([&] { return !target.pasted().isEmpty() || !test.told().isEmpty(); }, 30'000) && !target.pasted().isEmpty();
    QTest::qWait(1'500);
    if (arrived) {
        CHECK(target.count(picture.leftJustified(60 * 1024 * 1024, ' ')) == 1);
        CHECK(test.told().isEmpty());
    } else {
        CHECK(target.keys().isEmpty());
        CHECK(test.told() == QStringList{copiedPressCtrlV});
    }
}

TEST_CASE("Paste on X11")
{
    Desktop desktop(false);
    pastesEverything(desktop);
}

TEST_CASE("Paste with the Russian layout")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland, {.layouts = "ru,us"});
    if (!isWayland)
        REQUIRE(QProcess::execute("setxkbmap", {"ru,us"}) == 0);
    {
        PastingClip test(desktop, {"alpha"});
        PasteTarget target(desktop);
        test.choose(target);
        CHECK(target.gets("alpha"));
        CHECK(eventually([&] { return target.keys() == ctrlV; })); // the place of V on the English layout
        CHECK(test.told().isEmpty());
    }
    if (!isWayland)
        REQUIRE(QProcess::execute("setxkbmap", {"us"}) == 0);
}

namespace {

// Whether a V alone is only a V: with Ctrl still down it would paste.
void checkNoKeyIsDown(Desktop& desktop, PasteTarget& target)
{
    target.forget();
    desktop.press({"v"});
    CHECK(eventually([&] { return target.keys() == QByteArrayList{"down 55", "up 55"}; }));
    CHECK(target.pasted().isEmpty());
}

} // namespace

TEST_CASE("Target loses the keyboard between the keys")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    const bool isBeforeV = GENERATE(true, false);
    PastingClip test(desktop, {"alpha"}, "paste-gap=600");
    PasteTarget other(desktop, {"--desktop-file", "org.example.other"});
    PasteTarget target(desktop, {"--takes", "nothing"});
    test.choose(target);
    REQUIRE(eventually([&] { return target.keys().contains(isBeforeV ? "down 37" : "down 55"); }));
    other.forget();
    other.activate();
    REQUIRE(other.becomesActive());
    QTest::qWait(100);
    CHECK_FALSE(other.keys().contains("down 55"));
    checkNoKeyIsDown(desktop, other);
    CHECK(target.keys().contains("down 55") == !isBeforeV);
    CHECK(test.tells(copiedPressCtrlV));
}

TEST_CASE("Clip ends between the keys")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    const int signal = GENERATE(SIGKILL, SIGTERM);
    PastingClip test(desktop, {"alpha"}, "paste-gap=3000,paste-limit=5000");
    PasteTarget target(desktop, {"--takes", "nothing"});
    test.choose(target);
    REQUIRE(eventually([&] { return target.keys().contains("down 55"); }, 10'000));
    killProcess(test.clip.clips().value(0), signal);
    // After a crash on X11 the recorder has to start Clip again first.
    const bool isLater = !isWayland && signal == SIGKILL;
    const bool areReleased = eventually([&] { return target.keys().contains("up 55") && target.keys().contains("up 37"); }, isLater ? 10'000 : 300);
    INFO("signal " << signal << ", clip: " << test.clip.clips().size() << ", clip-recorder: " << test.clip.recorders().size()
                   << ", keys: " << target.keys().join(' ').toStdString());
    CHECK(areReleased);
    checkNoKeyIsDown(desktop, target);
    if (!isWayland)
        CHECK_FALSE(QFile::exists(test.clip.environment.value("XDG_RUNTIME_DIR") + "/clip/keys-down"));
}

TEST_CASE("Keys are up before a long transfer")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    PastingClip test(desktop, {}, "log=1");
    const QByteArray picture = pngOf({20, 10});
    {
        const Offering offer({"--format", "image/png=" + escaped(picture), "--size", "60"});
        REQUIRE(eventually([&] { return test.clip.titles().size() == 1; }, 30'000));
    }
    PasteTarget target(desktop, {"--takes", "picture", "--slow", "5000"});
    test.choose(target);
    CHECK(target.gets(picture.leftJustified(60 * 1024 * 1024, ' '), 30'000));
    CHECK(target.pasted().size() == 1);
    CHECK(eventually([&] { return target.keys() == ctrlV; }));
    // Clip's own clock, because the target sees nothing while it reads.
    REQUIRE(eventually([&] { return test.errors().contains(" held="); }));
    const QByteArray errors = test.errors();
    const int held = errors.sliced(errors.indexOf(" held=") + 6).split(' ').first().toInt();
    INFO(held);
    CHECK(held <= 100);
    CHECK(test.told().isEmpty());
}

TEST_CASE("Hundred pastes in a row")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    PastingClip test(desktop, {});
    PasteTarget target(desktop, {"--takes", "text"});
    for (int i = 1; i <= 100; ++i) {
        INFO(i);
        const QByteArray text = "text " + QByteArray::number(i);
        REQUIRE(test.clip.records(QString::fromLatin1(text)));
        test.choose(target);
        REQUIRE(target.gets(text));
        REQUIRE(target.becomesActive());
        REQUIRE(target.pasted().size() == i); // so in order, and each once
    }
    QTest::qWait(1'500);
    CHECK(target.pasted().size() == 100);
    CHECK(test.told().isEmpty());
    CHECK(test.clip.titles().size() == 100);
}

namespace {

class PlayedScreenSaver : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.ScreenSaver")
public:
    PlayedScreenSaver() { m_service.offer("/org/freedesktop/ScreenSaver", this); }
public slots:
    bool GetActive() const { return true; }

private:
    PlayedService m_service{QStringLiteral("org.freedesktop.ScreenSaver")};
};

} // namespace

TEST_CASE("Locked X11 session gets no keys")
{
    Desktop desktop(false);
    const PlayedScreenSaver locked;
    PastingClip test(desktop, {"alpha"});
    PasteTarget target(desktop);
    test.choose(target);
    CHECK(test.tells(copiedPressCtrlV));
    CHECK(target.keys().isEmpty());
}

TEST_CASE("Note about keys on another display")
{
    Desktop desktop(false);
    PastingClip test(desktop, {"alpha"});
    const QString path = test.clip.environment.value("XDG_RUNTIME_DIR") + "/clip/keys-down";
    test.clip.end();
    QFile note(path);
    REQUIRE(note.open(QIODevice::WriteOnly));
    note.write(":4711");
    note.close();
    test.clip.start();
    QTest::qWait(300);
    CHECK(QFile::exists(path));
}

#include "paste_desktop_test.moc"

TEST_CASE("Enter pastes from the small window")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    QStringList texts; // so many that a row is in the middle of the window
    for (int i = 1; i <= 8; ++i)
        texts << QStringLiteral("text %1").arg(i);
    PastingClip test(desktop, texts);
    const QByteArray html = "<b>bold words</b>";
    {
        const Offering offer({"--text", "bold words", "--html", html});
        REQUIRE(eventually([&] { return test.clip.titles().size() == 9; }));
    }
    PasteTarget target(desktop);
    for (const auto& [key, content] : {std::pair("enter", html), std::pair("shift+enter", QByteArray("bold words")),
                                       std::pair("alt+2", QByteArray("text 8"))}) {
        INFO(key);
        target.forget();
        test.choose(target, {key});
        CHECK(target.gets(content));
        CHECK(target.becomesActive());
        QTest::qWait(300); // the same content in other formats comes a little later
    }
    target.forget();
    test.clip.command();
    REQUIRE(target.becomesActive(false));
    const QList<Seen> windows = test.clip.windows();
    REQUIRE(windows.size() == 1);
    const QPoint middle = windows.first().frame.center();
    desktop.press({QStringLiteral("click:%1,%2").arg(middle.x()).arg(middle.y())});
    REQUIRE(eventually([&] { return !target.pasted().isEmpty(); }));
    CHECK(target.becomesActive());
    CHECK(test.clip.windows().isEmpty());
    QTest::qWait(1'200);
    CHECK(std::ranges::count_if(texts, [&](const QString& text) { return target.count(text.toUtf8()) > 0; }) == 1);
    CHECK(target.keys().count("down 55") == 1);
    CHECK(test.told().isEmpty());
}

TEST_CASE("Combination is taken in the system")
{
    Desktop desktop(true, {.hasShortcuts = true});
    PastingClip test(desktop, {"alpha"});
    QTest::qWait(500); // until its functions are known there
    setInPlasma("paste-plain", QKeySequence("Ctrl+Shift+V"));
    PasteTarget target(desktop, {"--desktop-file", "org.kde.konsole", "--terminal"});
    test.choose(target);
    CHECK(test.tells("Скопировано. Clip не может вставить: сочетание Ctrl+Shift+V занято в системе"));
    QTest::qWait(1'200);
    CHECK(test.told().size() == 1); // the function would have said something, too
    CHECK(target.keys().isEmpty());
    CHECK(pasted().value("text/plain") == "alpha");
    // Other programs get Ctrl+V, which is free.
    PasteTarget editor(desktop);
    test.choose(editor);
    CHECK(editor.gets("alpha"));
    CHECK(test.told().size() == 1);
}

TEST_CASE("KWin refuses access")
{
    SECTION("the real one")
    {
        Desktop desktop(true, {.isStrict = true});
        PastingClip test(desktop, {});
        QByteArray errors;
        CHECK(eventually([&] { return (errors = test.errors()).contains("clip: KWin does not let Clip paste"); }, 10'000));
        CHECK(errors.count("does not let Clip paste") == 1);
    }
    SECTION("what the windows say")
    {
        PlayedNotifications notifications;
        PlayedPaste played;
        played.desktop.below = played.desktop.before = PlayedPasteDesktop::target();
        played.desktop.where = app::PasteDesktop::Access::Pending;
        QuickTest test;
        test.language = GENERATE(app::Language::Russian, app::Language::English);
        const bool isRussian = test.language == app::Language::Russian;
        prepare(test.file, [](HistoryStore& store) { REQUIRE(store.add(textCopy("alpha"))); });
        test.begin();
        test.quick->pasteWith(played.desktop, played.paste);
        test.window->attach(played.desktop, played.paste);
        test.window->showFresh();
        REQUIRE(test.settled());
        auto* notice = test.child<QLabel>("pasteRefused");
        CHECK_FALSE(notice->isVisible()); // it is not known yet
        played.desktop.where = app::PasteDesktop::Access::Refused;
        played.desktop.tellChange();
        CHECK(notice->isVisible());
        CHECK(notice->text() == (isRussian ? u"Рабочий стол не даёт Clip вставлять записи. Clip копирует их, вставляйте сочетанием Ctrl+V."
                                           : u"The desktop does not let Clip paste. Clip copies the entries; press Ctrl+V to paste them."));
        test.window->resize(test.window->minimumSizeHint());
        QTest::qWait(100);
        CHECK(notice->height() >= notice->heightForWidth(notice->width()));
        test.window->grab().save(isRussian ? "paste-refused-ru.png" : "paste-refused-en.png");
        const bool isDismissed = GENERATE(true, false);
        if (isDismissed) {
            test.click("pasteRefusedDismiss");
            CHECK_FALSE(notice->isVisible());
        }
        test.window->close();
        test.window->showFresh();
        REQUIRE(test.settled());
        played.desktop.tellChange();
        CHECK_FALSE(notice->isVisible());
        test.window->close();

        test.show();
        CHECK(test.said("quickEnter") == (isRussian ? u"копировать" : u"copy"));
        test.hit(Qt::Key_Return);
        REQUIRE(eventually([&] { return notifications.told.size() == 1; }));
        CHECK(notifications.told.first().title == (isRussian ? u"Скопировано. Нажмите Ctrl+V" : u"Copied. Press Ctrl+V"));
        CHECK(QApplication::clipboard()->text() == u"alpha");
        CHECK(played.desktop.sent.isEmpty());
    }
}

TEST_CASE("Enter pastes from the main window")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    PastingClip test(desktop, {"plain words"});
    const QByteArray html = "<b>bold words</b>";
    {
        const Offering offer({"--text", "bold words", "--html", html});
        REQUIRE(eventually([&] { return test.clip.titles().size() == 2; }));
    }
    PasteTarget target(desktop);
    const QStringList held = isWayland ? QStringList{"down:enter", "wait:600", "up:enter"}
                                       : QStringList{"down:enter", "wait:300", "repeat:enter", "wait:300", "up:enter"};
    for (const auto& [keys, content] : {std::pair(QStringList{"enter"}, html), std::pair(QStringList{"shift+enter"}, QByteArray("bold words")),
                                        std::pair(QStringList{"down", "enter"}, QByteArray("plain words")), std::pair(held, html)}) {
        INFO(keys.join(' ').toStdString());
        target.forget();
        test.clip.command({});
        REQUIRE(target.becomesActive(false));
        QTest::qWait(500); // until the list is there
        desktop.press(keys);
        CHECK(target.gets(content));
        CHECK(target.becomesActive());
        CHECK(test.clip.windows().isEmpty());
        CHECK(eventually([&] { return target.keys() == ctrlV; })); // nothing of the user's keys
    }
    QTest::qWait(1'200);
    CHECK(test.told().isEmpty());
}

TEST_CASE("Program used before the panel")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    PastingClip test(desktop, {"alpha"});
    PasteTarget target(desktop);
    QTest::qWait(300); // Clip has heard of it
    PasteTarget panel(desktop, {"--desktop-file", "org.kde.plasmashell"});
    test.clip.command({});
    REQUIRE(panel.becomesActive(false));
    QTest::qWait(500);
    desktop.press({"enter"});
    CHECK(target.gets("alpha"));
    CHECK(target.becomesActive());
    CHECK(panel.pasted().isEmpty());
    CHECK(panel.keys().isEmpty());
}

TEST_CASE("Program used before has gone")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    PastingClip test(desktop, {"alpha"});
    PasteTarget target(desktop);
    const QByteArray how = GENERATE("close\n", "minimise\n");
    INFO(how.toStdString());
    test.clip.command({});
    REQUIRE(target.becomesActive(false));
    QTest::qWait(500);
    target.write(how);
    QTest::qWait(500);
    desktop.press({"enter"});
    CHECK(eventually([&] { return pasted().value("text/plain") == "alpha"; }));
    QTest::qWait(300);
    CHECK(test.clip.windows().size() == 1); // only copied, and the window says so
    CHECK(target.keys().isEmpty());
    CHECK(target.pasted().isEmpty());
}

TEST_CASE("Hint names the program")
{
    // What the hint shows is lastUsed(), see "Hint for Enter in the main window".
    Desktop desktop(false);
    const auto known = recorder::DesktopEntries::read({}, {});
    const recorder::DesktopEntries* entries = &known;
    app::PasteX11 windows([&] { return entries; });
    const auto name = [&] { return windows.lastUsed().value_or(app::Target{}).program; };
    CHECK(name().isEmpty());
    PasteTarget first(desktop, {"--desktop-file", "org.example.first"});
    CHECK(eventually([&] { return name() == u"org.example.first"; }));
    QWidget own;
    own.show();
    own.activateWindow();
    REQUIRE(QTest::qWaitForWindowActive(&own));
    CHECK(name() == u"org.example.first");
    SECTION("closed, and another one")
    {
        int changes = 0;
        QObject::connect(&windows, &app::PasteDesktop::changed, &own, [&] { ++changes; });
        first.write("close\n");
        CHECK(eventually([&] { return changes > 0 && name().isEmpty(); }));
        PasteTarget second(desktop, {"--desktop-file", "org.example.second"});
        CHECK(eventually([&] { return name() == u"org.example.second"; }));
    }
    SECTION("hidden, as programs do that go on in the tray")
    {
        first.write("hide\n");
        CHECK(eventually([&] { return name().isEmpty(); }));
        first.write("show\n");
        CHECK(eventually([&] { return name() == u"org.example.first"; }));
    }
    SECTION("minimised")
    {
        int changes = 0;
        QObject::connect(&windows, &app::PasteDesktop::changed, &own, [&] { ++changes; });
        first.write("minimise\n");
        CHECK(eventually([&] { return changes > 0 && name().isEmpty(); }));
        first.write("show\n");
        CHECK(eventually([&] { return name() == u"org.example.first"; }));
    }
}

TEST_CASE("Windows from before the programs are known")
{
    Desktop desktop(false);
    const recorder::DesktopEntries* entries = nullptr;
    app::PasteX11 windows([&] { return entries; });
    PasteTarget target(desktop, {"--desktop-file", "org.example.first"});
    PasteTarget panel(desktop, {"--desktop-file", "org.kde.plasmashell"});
    QWidget own;
    own.show();
    own.activateWindow();
    REQUIRE(QTest::qWaitForWindowActive(&own));
    CHECK_FALSE(windows.lastUsed());
    CHECK(windows.access() == app::PasteDesktop::Access::Pending);
    const auto known = recorder::DesktopEntries::read({}, {});
    entries = &known;
    int changes = 0;
    QObject::connect(&windows, &app::PasteDesktop::changed, &own, [&] { ++changes; });
    windows.programsKnown();
    CHECK(changes == 1);
    REQUIRE(windows.lastUsed());
    CHECK(windows.lastUsed()->program == u"org.example.first");
}

TEST_CASE("Another window becomes active while Clip is held up")
{
    // As when a program takes a large picture slowly: what the desktop has said meanwhile waits, and so does the hotkey.
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    PastingClip test(desktop, {"alpha"});
    PasteTarget first(desktop, {"--desktop-file", "org.example.first", "--takes", "text"});
    PasteTarget second(desktop, {"--desktop-file", "org.example.second", "--takes", "text"});
    const pid_t clip = static_cast<pid_t>(test.clip.clips().value(0));
    REQUIRE(clip > 1);
    for (int i = 0; i < 5; ++i) {
        first.activate();
        REQUIRE(first.becomesActive());
        REQUIRE(second.becomesActive(false)); // Qt tells this 100 ms later on X11; by then Clip has heard of it too
        REQUIRE(::kill(clip, SIGSTOP) == 0);
        QDBusMessage call = QDBusMessage::createMethodCall("org.clip.Clip", "/org/clip/Clip", "org.freedesktop.Application", "ActivateAction");
        call << QStringLiteral("quick") << QVariantList() << QVariantMap();
        QDBusConnection::sessionBus().asyncCall(call);
        second.activate();
        const bool isSwitched = second.becomesActive();
        REQUIRE(::kill(clip, SIGCONT) == 0);
        REQUIRE(isSwitched);
        REQUIRE(second.becomesActive(false));
        desktop.press({"enter"});
        CHECK(eventually([&] { return second.count("alpha") == 1; }));
        CHECK(second.becomesActive());
        CHECK(eventually([&] { return second.keys().contains("up 37"); })); // else the next window gets that
        second.forget();
        REQUIRE(first.becomesActive(false));
        CHECK(first.pasted().isEmpty());
        CHECK(first.keys().isEmpty());
    }
}

TEST_CASE("Clip follows its settings")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    const WrittenSettings settings("program/formatting", "leave");
    PastingClip test(desktop, {}, {}, settings.environment());
    const QByteArray html = "<b>bold words</b>";
    {
        const Offering offer({"--text", "bold words", "--html", html});
        REQUIRE(eventually([&] { return test.clip.titles().size() == 1; }));
    }
    PasteTarget target(desktop);
    for (const bool isSmall : {true, false}) {
        for (const auto& [key, content] : {std::pair("enter", QByteArray("bold words")), std::pair("shift+enter", html)}) {
            INFO((isSmall ? "small " : "main ") << key);
            target.forget();
            test.clip.command(isSmall ? QStringList{"--quick"} : QStringList{});
            REQUIRE(target.becomesActive(false));
            QTest::qWait(500); // until the list is there
            desktop.press({key});
            CHECK(target.gets(content));
            QTest::qWait(300); // the same content in other formats comes a little later
            CHECK((target.count(html) > 0) == (content == html));
            CHECK(target.becomesActive());
        }
    }
    CHECK(test.told().isEmpty());
}

TEST_CASE("Copy keys held")
{
    const bool isWayland = GENERATE(true, false);
    const bool isCtrlFirst = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11") << (isCtrlFirst ? ", Ctrl released first" : ", C released first"));
    Desktop desktop(isWayland);
    PastingClip test(desktop, {"alpha", "beta"});
    PasteTarget target(desktop);
    test.clip.command();
    REQUIRE(target.becomesActive(false));
    target.forget();
    QStringList keys{"down:ctrl", "down:c", "wait:800"};
    if (!isWayland)
        keys << "repeat:c"; // a slow program sees the release alone
    keys << "wait:1200" << (isCtrlFirst ? "up:ctrl" : "up:c") << "wait:600" << (isCtrlFirst ? "up:c" : "up:ctrl");
    if (!isWayland)
        keys.prepend("--x11");
    OtherProgram fingers(CLIP_KEYS, keys);
    QTest::qWait(1'500);
    CHECK_FALSE(target.isActive());
    CHECK(test.clip.windows().size() == 1);
    REQUIRE(fingers.wait() == 0);
    CHECK(target.becomesActive());
    CHECK(test.tells(copiedPressCtrlV));
    QTest::qWait(500);
    CHECK(target.keys().isEmpty());
    CHECK(target.pasted().isEmpty());
    desktop.press({"ctrl+v"});
    CHECK(target.gets("beta"));
    CHECK(test.clip.titles().size() == 2);
}

TEST_CASE("Copy keys with the Russian layout")
{
    const bool isWayland = GENERATE(true, false);
    const char* layouts = GENERATE("ru,us", "ru");
    INFO((isWayland ? "KWin, " : "X11, ") << layouts);
    Desktop desktop(isWayland, {.layouts = layouts});
    if (!isWayland)
        REQUIRE(QProcess::execute("setxkbmap", {"-layout", layouts}) == 0);
    {
        PastingClip test(desktop, {"alpha", "beta"});
        PasteTarget target(desktop);
        test.clip.command();
        REQUIRE(target.becomesActive(false));
        target.forget();
        desktop.press({"down", "ctrl+c"});
        CHECK(target.becomesActive());
        CHECK(test.tells(copiedPressCtrlV));
        QTest::qWait(300);
        CHECK(target.keys().isEmpty());
        desktop.press({"ctrl+v"});
        CHECK(target.gets("alpha"));
    }
    if (!isWayland)
        REQUIRE(QProcess::execute("setxkbmap", {"-layout", "us"}) == 0);
}
