#include "kwin.hpp"
#include "kwin_programs.hpp"
#include "reader_fixture.hpp"
#include "recording_fixture.hpp"
#include "running_clip.hpp"
#include "x11_program.hpp"

#include <catch2/generators/catch_generators.hpp>

#include <QDBusVirtualObject>
#include <QDirIterator>
#include <QElapsedTimer>

#include <xcb/xcb.h>

using namespace clip;
using namespace clip::handover;
using namespace clip::recorder;
using namespace clip::test;

namespace {

// A desktop entry in the folder of this test program's user.
class Installed {
public:
    explicit Installed(const QString& id)
    {
        const QString folder = qEnvironmentVariable("XDG_DATA_HOME") + "/applications";
        QDir().mkpath(folder);
        m_file.setFileName(folder + '/' + id + ".desktop");
        REQUIRE(m_file.open(QIODevice::WriteOnly));
        m_file.write("[Desktop Entry]\nType=Application\nName=" + nameOf(id).toUtf8() + "\n");
        m_file.close();
        m_program = {id, nameOf(id)};
    }
    ~Installed() { m_file.remove(); }
    operator Program() const { return m_program; }

private:
    static QString nameOf(const QString& id) { return "Program " + id.section('.', -1); }
    QFile m_file;
    Program m_program;
};

QStringList window(const QString& id, const QString& text)
{
    return {"--window", id, "--text", text, "--on-key"};
}

// The recorder gets the program only after the copy has reached clip's store.
std::optional<Program> programOf(const ClipRecording& reading, const QString& title)
{
    REQUIRE(eventually([&] { return reading.titles().value(0) == title; }));
    return reading.newest().summary.program;
}

// A bus of its own with a KWin that can be stopped.
class StoppableKWin {
public:
    explicit StoppableKWin(const QString& active) : m_before(qgetenv("DBUS_SESSION_BUS_ADDRESS"))
    {
        m_bus.start("dbus-daemon", {"--session", "--nofork", "--print-address"});
        REQUIRE(eventually([&] { return m_bus.canReadLine(); }));
        qputenv("DBUS_SESSION_BUS_ADDRESS", m_bus.readLine().trimmed());
        m_process.start(PLAYED_KWIN, {active});
        REQUIRE(says("ready"));
        qputenv("CLIP_TEST_TIMES", "compositor=" + QByteArray::number(m_process.processId()));
    }
    ~StoppableKWin()
    {
        qputenv("DBUS_SESSION_BUS_ADDRESS", m_before);
        qunsetenv("CLIP_TEST_TIMES");
        for (QProcess* process : {&m_process, &m_bus}) {
            process->kill();
            process->waitForFinished();
        }
    }
    [[nodiscard]] bool says(const QByteArray& line)
    {
        return eventually([&] { m_said += m_process.readAll(); return m_said.contains(line); });
    }
    void stop() const { killProcess(m_process.processId(), SIGSTOP); }
    qint64 pid() const { return m_process.processId(); }

private:
    const QByteArray m_before;
    QProcess m_bus;
    QProcess m_process;
    QByteArray m_said;
};

template <class Reply> std::unique_ptr<Reply, decltype(&std::free)> owned(Reply* reply)
{
    return {reply, &std::free};
}

// A program of its own for the X server.
class X11Client {
public:
    X11Client() { REQUIRE(xcb_connection_has_error(x) == 0); }
    ~X11Client() { xcb_disconnect(x); }
    X11Client(const X11Client&) = delete;
    X11Client& operator=(const X11Client&) = delete;

    xcb_atom_t atom(const QByteArray& name) const
    {
        return owned(xcb_intern_atom_reply(x, xcb_intern_atom(x, 0, static_cast<uint16_t>(name.size()), name.constData()), nullptr))->atom;
    }
    // Never shown, so no window manager knows it.
    xcb_window_t window() const
    {
        const xcb_window_t id = xcb_generate_id(x);
        xcb_create_window(x, XCB_COPY_FROM_PARENT, id, root, 0, 0, 1, 1, 0, XCB_WINDOW_CLASS_INPUT_ONLY, XCB_COPY_FROM_PARENT, 0, nullptr);
        return finish(id);
    }
    void set(xcb_window_t window, const QByteArray& property, const QByteArray& text) const
    {
        xcb_change_property(x, XCB_PROP_MODE_REPLACE, window, atom(property), atom("UTF8_STRING"), 8, static_cast<uint32_t>(text.size()), text.constData());
        finish(0);
    }
    void set(xcb_window_t window, const QByteArray& property, xcb_atom_t type, uint32_t value) const
    {
        xcb_change_property(x, XCB_PROP_MODE_REPLACE, window, atom(property), type, 32, 1, &value);
        finish(0);
    }
    QList<uint32_t> numbers(xcb_window_t window, const QByteArray& property) const
    {
        const auto reply = owned(xcb_get_property_reply(x, xcb_get_property(x, 0, window, atom(property), XCB_ATOM_ANY, 0, 1'000), nullptr));
        const auto* first = static_cast<const uint32_t*>(xcb_get_property_value(reply.get()));
        return reply->format == 32 ? QList<uint32_t>(first, first + reply->value_len) : QList<uint32_t>();
    }
    uint32_t finish(uint32_t value) const // when the server has done everything
    {
        owned(xcb_get_input_focus_reply(x, xcb_get_input_focus(x), nullptr));
        return value;
    }
    // Asks the window manager, as a task bar does.
    void activate(const QByteArray& windowClass) const
    {
        const auto find = [&] {
            for (const uint32_t window : numbers(root, "_NET_CLIENT_LIST")) {
                const auto reply = owned(xcb_get_property_reply(x, xcb_get_property(x, 0, window, XCB_ATOM_WM_CLASS, XCB_ATOM_ANY, 0, 100), nullptr));
                if (QByteArray(static_cast<const char*>(xcb_get_property_value(reply.get())), xcb_get_property_value_length(reply.get())).contains(windowClass))
                    return window;
            }
            return uint32_t(XCB_NONE);
        };
        REQUIRE(eventually([&] { return find() != XCB_NONE; }));
        xcb_client_message_event_t message{};
        message.response_type = XCB_CLIENT_MESSAGE;
        message.format = 32;
        message.window = find();
        message.type = atom("_NET_ACTIVE_WINDOW");
        message.data.data32[0] = 2;
        xcb_send_event(x, 0, root, XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY, reinterpret_cast<const char*>(&message));
        finish(0);
        REQUIRE(eventually([&] { return numbers(root, "_NET_ACTIVE_WINDOW") == QList<uint32_t>{message.window}; }));
    }

    xcb_connection_t* const x = xcb_connect(nullptr, nullptr);
    const xcb_window_t root = xcb_setup_roots_iterator(xcb_get_setup(x)).data->root;
};

} // namespace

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
    const qint64 recorder = reading.recording->recorderPid();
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
        said += clip.process.readAllStandardError() + clip.process.readAllStandardOutput();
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
