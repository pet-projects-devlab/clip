#include "database.hpp"
#include "kwin.hpp"
#include "kwin_programs.hpp"
#include "program_fixture.hpp"
#include "reader_fixture.hpp"
#include "x11_program.hpp"

#include <catch2/generators/catch_generators.hpp>

#include <QDBusVirtualObject>
#include <QDirIterator>
#include <QElapsedTimer>

using namespace clip;
using namespace clip::handover;
using namespace clip::recorder;
using namespace clip::test;

namespace {

void checkNames(KWin& kwin, const ClipRecording& reading, const Program& one, const Program& two, const Program& x11)
{
    kwin.useWayland();
    Offering first(window("org.example.one", "from one"));
    Offering second(window("org.example.two", "from two"));
    kwin.useX11();
    Offering third(window("org.example.x11", "from x11"));

    for (int round = 0; round < 2; ++round) {
        kwin.activate("org.example.one");
        first.copy();
        CHECK(programOf(reading, "from one") == one);
        kwin.activate("org.example.two");
        second.copy();
        CHECK(programOf(reading, "from two") == two);
    }
    kwin.activate("org.example.x11");
    third.copy();
    CHECK(programOf(reading, "from x11") == x11);

    // The known limit: a program that copies without being the active one. (After an X11 program only such a copy
    // reaches KWin here, because the active window's needs the number of a real key press.)
    kwin.activate("org.example.two");
    first.copy();
    CHECK(programOf(reading, "from one") == two);
}

} // namespace

TEST_CASE("Source of copies on KDE Wayland")
{
    KWin kwin;
    const Installed one("org.example.one"), two("org.example.two"), x11("org.example.x11");
    const ClipRecording reading;
    checkNames(kwin, reading, one, two, x11);
}

TEST_CASE("Names after KWin has crashed")
{
    KWin kwin;
    const Installed one("org.example.one"), two("org.example.two"), x11("org.example.x11");
    qputenv("QT_WAYLAND_RECONNECT", "1"); // as Plasma does
    const ClipRecording reading;
    qunsetenv("QT_WAYLAND_RECONNECT");
    const qint64 recorder = reading.recording->recorderPid();
    const Offering offer({"--text", "before"});
    REQUIRE(eventually([&] { return reading.titles().value(0) == u"before"; }));
    kwin.replace();
    REQUIRE(eventually([&] { return kwin.isLoaded("clip-source"); }, 10'000));
    checkNames(kwin, reading, one, two, x11);
    CHECK(reading.recording->recorderPid() == recorder);
}

TEST_CASE("Copy while Clip was reading")
{
    KWin kwin;
    const Installed one("org.example.one"), two("org.example.two");
    const ClipRecording reading;
    Offering second(window("org.example.two", "second"));
    // Either the first reading waits for the program, or one of its later ones.
    const bool isTextSilent = GENERATE(true, false);
    Offering slow(window("org.example.one", "first") + QStringList{"--html", "<b>first", "--silent", isTextSilent ? "text/plain;charset=utf-8" : "text/html"});
    kwin.activate("org.example.one");
    const int before = reading.readings;
    slow.copy();
    REQUIRE(eventually([&] { return reading.readings > before; }));
    QTest::qWait(200);
    kwin.activate("org.example.two", 200);
    second.copy();
    CHECK_FALSE(programOf(reading, "second"));

    // The doubt is over when this is.
    QTest::qWait(1'000);
    second.copy();
    REQUIRE(eventually([&] { return reading.copies.size() == (isTextSilent ? 2 : 3); }));
    CHECK(reading.copies.last().program == Program(two));
}

TEST_CASE("Copy while Clip was looking at files")
{
    // Nothing of the clipboard is read then, but changes wait all the same.
    KWin kwin;
    qputenv("CLIP_TEST_TIMES", "lookup=450");
    const Installed one("org.example.one"), two("org.example.two");
    const ClipRecording reading;
    kwin.useX11(); // on Wayland Qt offers no list of files this way
    const Offering other(window("org.example.two", "unused"));
    Offering second(window("org.example.one", "second"));
    Offering slow({"--window", "org.example.one", "--files", "file:///etc/hostname", "--on-key"});
    kwin.activate("org.example.one");
    slow.copy();
    REQUIRE(eventually([&] { return slow.requests().contains("text/uri-list"); }));
    QTest::qWait(50); // the looking has begun
    REQUIRE(reading.copies.isEmpty()); // and goes on
    second.copy();
    kwin.activate("org.example.two", 0);
    CHECK(programOf(reading, "second").value_or(Program{}).id.toStdString() == ""); // "two" would be wrong
    qunsetenv("CLIP_TEST_TIMES");
}

TEST_CASE("Active window becomes that of another program")
{
    // As LibreOffice's start window does when it opens a document.
    KWin kwin;
    const Installed one("org.example.one"), two("org.example.two");
    const ClipRecording reading;
    kwin.useX11();
    Offering offer(window("org.example.one", "text"));
    kwin.activate("org.example.one");
    offer.rename("org.example.two");
    offer.copy();
    CHECK(programOf(reading, "text") == Program(two));
}

TEST_CASE("Built for another version of Qt")
{
    // Then Qt does not give its connection to the compositor, as on a system whose Qt was updated before Clip.
    KWin kwin;
    qputenv("CLIP_TEST_TIMES", "connection=0");
    const Installed one("org.example.one");
    ClipRecording reading;
    qunsetenv("CLIP_TEST_TIMES");
    CHECK(eventually([&] { return reading.namings == QList<bool>{false}; }));
    CHECK(reading.lastState == State{RecorderState::Recording, "other-qt"});
    CHECK(reading.recording->doesNotFitQt());
    const qint64 recorder = reading.recording->recorderPid();
    CHECK(reading.recording->doesNotFitQt());
    Offering offer(window("org.example.one", "text"));
    kwin.activate("org.example.one");
    offer.copy();
    CHECK_FALSE(programOf(reading, "text"));
    kwin.useX11(); // whose passwords still stay out
    const Offering password({"--text", "hunter2", "--mark", "secret"});
    REQUIRE(eventually([&] { return !reading.results.isEmpty() && reading.results.last() == ReadingResult::KeptOut; }));
    CHECK(reading.titles().value(0) == u"text");
    CHECK(reading.recording->recorderPid() == recorder); // another one would have read the copies as well
}

TEST_CASE("Recorder says whether it can name programs")
{
    SECTION("under KWin")
    {
        KWin kwin;
        ClipRecording reading;
        CHECK(eventually([&] { return !reading.namings.isEmpty() && reading.namings.last(); }));
        reading.namings.clear();
        kwin.replace();
        // The recorder ends with the display, sometimes before it can say that names are missing. The next one says how it is.
        CHECK(eventually([&] { return !reading.namings.isEmpty() && reading.namings.last(); }, 20'000));
        REQUIRE(eventually([&] { return reading.recording->recorderPid() > 0; }));
        reading.namings.clear();
        reading.killRecorder();
        CHECK(eventually([&] { return !reading.namings.isEmpty() && reading.namings.last(); }));
    }
    SECTION("in an X11 session")
    {
        ClipRecording reading;
        CHECK(eventually([&] { return reading.namings == QList<bool>{true}; }));
    }
}

TEST_CASE("Desktop does not answer")
{
    const KWin display;
    StoppableKWin kwin("org.example.one");
    SECTION("at a copy")
    {
        ClipRecording reading;
        REQUIRE(kwin.says("reported"));
        QTest::qWait(700);
        const Offering before({"--text", "before"});
        CHECK(programOf(reading, "before") == Program{"org.example.one", "org.example.one"});
        kwin.stop();
        const Offering offer({"--text", "text"});
        CHECK(eventually([&] { return reading.titles().value(0) == u"text"; }, 1'000));
        CHECK_FALSE(reading.newest().summary.program);
    }
    SECTION("while the script is being loaded, and the recorder ends")
    {
        kwin.stop();
        ClipRecording reading;
        const Offering offer({"--text", "text"});
        CHECK(eventually([&] { return reading.titles().value(0) == u"text"; }, 1'000));
        CHECK_FALSE(reading.newest().summary.program);
        const qint64 pid = reading.recording->recorderPid();
        killProcess(pid, SIGTERM);
        CHECK(eventually([&] { return ::kill(static_cast<pid_t>(pid), 0) != 0; }, 1'500));
    }
}

TEST_CASE("Program closes right after copying")
{
    const KWin display;
    StoppableKWin kwin("org.example.one");
    ClipRecording reading;
    REQUIRE(kwin.says("reported"));
    kwin.stop();
    for (int i = 1; i <= 5; ++i) {
        const QString text = "text " + QString::number(i);
        const Offering offer({"--window", "org.example.two", "--text", text, "--seconds", "0.02"});
        CHECK(eventually([&] { return reading.titles().value(0) == text; }));
    }
}

TEST_CASE("Titles stay out")
{
    const QByteArray title = "Unique title 7f3a";
    KWin kwin;
    const Installed one("org.example.one");
    QProcess monitor;
    monitor.start("dbus-monitor", {"--session"});
    RunningClip clip;
    QByteArray messages, said;
    const auto listen = [&] {
        messages += monitor.readAllStandardOutput();
        said += clip.errors() + clip.process.readAllStandardOutput();
    };
    Offering offer(window("org.example.one", "text") + QStringList{"--window-title", title});
    kwin.activate("org.example.one");
    offer.copy();
    REQUIRE(clip.has({"text"}));
    REQUIRE(eventually([&] { listen(); return messages.contains("org.example.one"); })); // the monitor sees the report
    QTest::qWait(300);
    listen();
    CHECK_FALSE(messages.contains(title));
    CHECK_FALSE(said.contains(title));
    monitor.kill();
    monitor.waitForFinished();
    int files = 0;
    for (const QString& folder : {QFileInfo(clip.history()).path(), clip.environment.value("XDG_RUNTIME_DIR")}) {
        QDirIterator all(folder, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
        while (all.hasNext()) {
            ++files;
            CHECK_FALSE(bytesOf(all.next()).contains(title));
        }
    }
    CHECK(files > 0);
}

TEST_CASE("Title as the name of a program")
{
    const auto [isWayland, isX11Window] = GENERATE(std::pair(true, false), std::pair(true, true), std::pair(false, true));
    INFO((isWayland ? "KWin" : "X11") << (isX11Window ? ", X11 window" : ", Wayland window"));
    std::optional<KWin> kwin;
    std::optional<X11Client> x11;
    if (isWayland)
        kwin.emplace();
    else
        x11.emplace();
    if (kwin && isX11Window)
        kwin->useX11();
    const QString title = "Letter to Anna";
    std::optional<Installed> installed;
    bool isNamed = false;
    SECTION("nothing is known by it") {}
    SECTION("a desktop entry is found by it")
    {
        installed.emplace("org.example.letters", title);
        isNamed = true;
    }
    const ClipRecording reading;
    Offering offer(titledWindow(title, "one"));
    kwin ? kwin->activate(title.toUtf8()) : x11->activate(title.toUtf8());
    QTest::qWait(700);
    offer.copy();
    CHECK(programOf(reading, "one") == (isNamed ? std::optional<Program>(*installed) : std::nullopt));
    offer.retitle("Letter to Boris"); // the class is still the old one
    Offering next(titledWindow(title + " 2", "two"));
    kwin ? kwin->activate((title + " 2").toUtf8()) : x11->activate((title + " 2").toUtf8());
    kwin ? kwin->activate(title.toUtf8()) : x11->activate(title.toUtf8());
    QTest::qWait(700);
    const auto before = reading.results.size();
    offer.copy();
    REQUIRE(eventually([&] { return reading.results.size() > before; }));
    QTest::qWait(300);
    CHECK(reading.newest().summary.program == (isNamed ? std::optional<Program>(*installed) : std::nullopt));
}

TEST_CASE("Program run by Mono")
{
    const QByteArray windowClass = "Database 7f3a";
    KWin kwin;
    kwin.useX11();
    QProcess monitor;
    monitor.start("dbus-monitor", {"--session"});
    RunningClip clip;
    const MonoProgram mono("Ledger"); // KeePass is excluded from the start
    Offering offer(mono.options(window(windowClass, "text") + QStringList{"--window-title", "another"}), mono.path());
    kwin.activate(windowClass);
    offer.copy();
    REQUIRE(clip.has({"text"}));
    QTest::qWait(500);
    const QByteArray messages = monitor.readAllStandardOutput(), said = clip.errors() + clip.process.readAllStandardOutput();
    CHECK(messages.contains("ActiveWindow")); // the monitor sees the report
    CHECK_FALSE(messages.contains(MonoProgram::password));
    monitor.kill();
    monitor.waitForFinished();
    {
        Database db(clip.history(), SQLITE_OPEN_READWRITE);
        CHECK(db.number("SELECT count(*) FROM program WHERE app_id = 'Ledger' AND name = 'Ledger'") == 1);
    }
    for (const QByteArray& hidden : {windowClass, QByteArray(MonoProgram::password)}) {
        CHECK_FALSE(said.contains(hidden));
        for (const QString& folder : {QFileInfo(clip.history()).path(), clip.environment.value("XDG_RUNTIME_DIR")}) {
            for (QDirIterator all(folder, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories); all.hasNext();)
                CHECK_FALSE(bytesOf(all.next()).contains(hidden));
        }
    }
}

TEST_CASE("Script is removed at the end")
{
    const KWin kwin;
    RunningClip clip(RunningClip::Quitting);
    REQUIRE(eventually([&] { return kwin.isLoaded("clip-source"); }));
    clip.process.write("q");
    REQUIRE(clip.haveEnded(5'000));
    CHECK_FALSE(kwin.isLoaded("clip-source"));
}

TEST_CASE("Recorder is replaced beside other scripts")
{
    // Notes what another script tells.
    class Receiver : public QDBusVirtualObject {
    public:
        QString introspect(const QString&) const override { return {}; }
        bool handleMessage(const QDBusMessage& message, const QDBusConnection&) override
        {
            told << message.arguments().value(0).toString();
            return true;
        }
        QStringList told;
    };
    KWin kwin;
    const Installed one("org.example.one"), two("org.example.two");
    ClipRecording reading;
    REQUIRE(eventually([&] { return kwin.isLoaded("clip-source"); }));
    Offering first(window("org.example.one", "from one"));
    Offering second(window("org.example.two", "from two"));
    Receiver receiver;
    QDBusConnection bus = QDBusConnection::sessionBus();
    REQUIRE(bus.registerVirtualObject("/other", &receiver));
    kwin.run("workspace.windowActivated.connect(w => callDBus('" + bus.baseService().toUtf8()
                 + "', '/other', 'org.example.Other', 'Active', w ? String(w.desktopFileName) : ''));", "other");

    reading.killRecorder();
    QTest::qWait(5'000); // its script may need the second way to be started
    CHECK(kwin.isLoaded("clip-source"));
    CHECK(kwin.isLoaded("other"));
    receiver.told.clear();
    kwin.activate("org.example.one");
    CHECK(receiver.told.count("org.example.one") == 1);
    first.copy();
    CHECK(programOf(reading, "from one") == Program(one));
    kwin.activate("org.example.two");
    second.copy();
    CHECK(programOf(reading, "from two") == Program(two));
    bus.unregisterObject("/other");
}

TEST_CASE("Source of copies on X11")
{
    const X11Client x11;
    const Installed one("org.example.one"), two("org.example.two");
    const ClipRecording reading;
    Offering first(window("org.example.one", "from one"));
    Offering second(window("org.example.two", "from two"));
    x11.activate("org.example.two"); // as the window manager does with a new window, perhaps only after the next line
    for (int round = 0; round < 2; ++round) {
        x11.activate("org.example.one");
        first.copy();
        CHECK(programOf(reading, "from one") == Program(one));
        x11.activate("org.example.two");
        second.copy();
        CHECK(programOf(reading, "from two") == Program(two));
    }
}

TEST_CASE("Program without a window on X11")
{
    const X11Client x11;
    const Installed one("org.example.one");
    const ClipRecording reading;
    const Offering active(window("org.example.one", "from one"));
    x11.activate("org.example.one");
    const Offering offer({"--text", "text"});
    CHECK_FALSE(programOf(reading, "text"));
}

TEST_CASE("Content from before the start has no source")
{
    const X11Client x11;
    const Installed one("org.example.one");
    Offering active(window("org.example.one", "from one"));
    x11.activate("org.example.one");
    active.copy();
    const ClipRecording reading;
    CHECK_FALSE(programOf(reading, "from one"));
}

TEST_CASE("Windows of X11 programs")
{
    const X11Client owner, other;
    const Installed one("org.example.one"), two("org.example.two");
    const auto setActive = [&](xcb_window_t window) { owner.set(owner.root, "_NET_ACTIVE_WINDOW", XCB_ATOM_WINDOW, window); };
    X11Programs programs(owner.x);
    const auto found = [&](xcb_window_t ownerWindow) {
        FoundProgram result = programs.find(programs.look(ownerWindow));
        result.possible.removeAll("clip_recorder_tests"); // the process of all these windows
        result.possible.sort();
        return result;
    };
    const xcb_window_t copying = owner.window(), active = owner.window(), foreign = other.window();
    const QByteArray wmClass = QByteArray("instance") + '\0' + "org.example.one" + '\0';

    setActive(active);
    CHECK_FALSE(found(copying).program); // it says nothing about itself
    CHECK(found(copying).possible.isEmpty());
    owner.set(active, "WM_CLASS", wmClass);
    CHECK(found(copying).program == Program(one));
    CHECK(found(copying).possible == QStringList{"org.example.one"});
    owner.set(active, "_GTK_APPLICATION_ID", "org.example.two");
    CHECK(found(copying).program == Program(two));
    owner.set(active, "_KDE_NET_WM_DESKTOP_FILE", "org.example.one");
    CHECK(found(copying).program == Program(one));

    // Another program has the clipboard.
    CHECK_FALSE(found(foreign).program);
    CHECK(found(foreign).possible == QStringList{"org.example.one"});
    other.set(foreign, "WM_CLASS", QByteArray("two") + '\0' + "org.example.two" + '\0');
    CHECK_FALSE(found(foreign).program);
    CHECK(found(foreign).possible == QStringList{"org.example.one", "org.example.two"});

    owner.set(active, "_NET_WM_STATE", XCB_ATOM_ATOM, owner.atom("_NET_WM_STATE_SKIP_TASKBAR"));
    CHECK(found(copying).program == Program(one)); // it has a visible desktop entry
    owner.set(active, "_KDE_NET_WM_DESKTOP_FILE", "unheard-of");
    owner.set(active, "WM_CLASS", QByteArray("a") + '\0' + "unheard-of" + '\0');
    CHECK_FALSE(found(copying).program);
    owner.set(active, "_NET_WM_WINDOW_TYPE", XCB_ATOM_ATOM, owner.atom("_NET_WM_WINDOW_TYPE_DESKTOP"));
    owner.set(active, "_KDE_NET_WM_DESKTOP_FILE", "org.example.one");
    CHECK_FALSE(found(copying).program);

    // It has gone, or nobody tells which one is active.
    xcb_destroy_window(owner.x, active);
    owner.finish(0);
    CHECK_FALSE(found(copying).program);
    setActive(XCB_NONE);
    CHECK_FALSE(found(copying).program);
    xcb_delete_property(owner.x, owner.root, owner.atom("_NET_ACTIVE_WINDOW"));
    CHECK_FALSE(found(copying).program);
    CHECK(xcb_poll_for_event(owner.x) == nullptr); // no error reaches the program's own events
}

TEST_CASE("Windows active before an X11 copy")
{
    const X11Client owner;
    const Installed one("org.example.one"), two("org.example.two"), three("org.example.three");
    const auto setActive = [&](xcb_window_t window) { owner.set(owner.root, "_NET_ACTIVE_WINDOW", XCB_ATOM_WINDOW, window); };
    const auto windowOf = [&](const QByteArray& id) {
        const xcb_window_t window = owner.window();
        owner.set(window, "_KDE_NET_WM_DESKTOP_FILE", id);
        return window;
    };
    const xcb_window_t first = windowOf("org.example.one"), second = windowOf("org.example.two"), third = windowOf("org.example.three");
    setActive(first);
    X11Programs programs(owner.x);
    const auto found = [&](uint32_t changedAt) {
        FoundProgram result = programs.find(programs.look(second, changedAt));
        result.possible.removeAll("clip_recorder_tests");
        result.possible.sort();
        return result;
    };

    SECTION("until half a second before the copy")
    {
        setActive(second);
        programs.noteActive(10'000);
        xcb_destroy_window(owner.x, first); // what it was is known already
        CHECK(found(10'100).possible == QStringList{"org.example.one", "org.example.two"});
        CHECK(found(10'100).program == Program(two)); // the name is found as before
        CHECK(found(10'490).possible == QStringList{"org.example.one", "org.example.two"});
        CHECK(found(10'510).possible == QStringList{"org.example.two"});
    }
    SECTION("several, and moments without a window")
    {
        setActive(XCB_NONE);
        programs.noteActive(10'000);
        setActive(third);
        programs.noteActive(10'100);
        setActive(second);
        programs.noteActive(10'200);
        CHECK(found(10'150).possible == QStringList{"org.example.one", "org.example.three", "org.example.two"}); // the copy came first
        CHECK(found(10'300).possible == QStringList{"org.example.one", "org.example.three", "org.example.two"});
        CHECK(found(10'600).possible == QStringList{"org.example.three", "org.example.two"});
        CHECK(found(20'000).possible == QStringList{"org.example.two"});
    }
    SECTION("the time of the server starts again")
    {
        setActive(second);
        programs.noteActive(0xffff'ff00);
        CHECK(found(0x50).possible == QStringList{"org.example.one", "org.example.two"});
        CHECK(found(0x200).possible == QStringList{"org.example.two"});
    }
    SECTION("the watch begins") // the time of that is not known, and the computer may have run for weeks
    {
        setActive(second);
        programs.noteActive(0);
        CHECK(found(3'000'000'000).possible == QStringList{"org.example.two"});
        CHECK(found(1'000).possible == QStringList{"org.example.two"});
    }
    SECTION("the windows cannot be followed")
    {
        const QByteArray display = qgetenv("DISPLAY");
        qputenv("DISPLAY", ":4711");
        programs.watch();
        qputenv("DISPLAY", display);
        setActive(second);
        CHECK(found(20'000).possible == QStringList{"org.example.two"});
    }
    SECTION("windows from long ago are forgotten")
    {
        for (uint32_t i = 0; i < 100; ++i) {
            setActive(i % 2 == 0 ? second : first);
            programs.noteActive(1'000 * i);
        }
        CHECK(programs.noted() <= 17);
        CHECK(programs.noted() >= 15);
        found(200'000);
        CHECK(programs.noted() == 1); // the active one
    }
    CHECK(xcb_poll_for_event(owner.x) == nullptr);
}
