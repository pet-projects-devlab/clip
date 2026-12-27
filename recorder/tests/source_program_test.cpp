#include "kwin.hpp"
#include "kwin_programs.hpp"
#include "recording_fixture.hpp"
#include "running_clip.hpp"

#include <catch2/generators/catch_generators.hpp>

#include <QDBusVirtualObject>
#include <QDirIterator>
#include <QElapsedTimer>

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

} // namespace

TEST_CASE("Source of copies on KDE Wayland")
{
    KWin kwin;
    const Installed one("org.example.one"), two("org.example.two"), x11("org.example.x11");
    const ClipRecording reading;
    Offering first(window("org.example.one", "from one"));
    Offering second(window("org.example.two", "from two"));
    kwin.useX11();
    Offering third(window("org.example.x11", "from x11"));

    for (int round = 0; round < 2; ++round) {
        kwin.activate("org.example.one");
        first.copy();
        CHECK(programOf(reading, "from one") == Program(one));
        kwin.activate("org.example.two");
        second.copy();
        CHECK(programOf(reading, "from two") == Program(two));
        kwin.activate("org.example.x11");
        third.copy();
        CHECK(programOf(reading, "from x11") == Program(x11));
    }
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
