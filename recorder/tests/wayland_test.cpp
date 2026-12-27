#include "recording_fixture.hpp"

#include <QDir>

#include <unistd.h>

using namespace clip;
using namespace clip::handover;
using namespace clip::test;

namespace {

// KWin without a screen, with a socket for Wayland programs and an X11 display for the others.
class KWin {
public:
    KWin()
    {
        QDir().mkdir("/tmp/.X11-unix");
        // Debian's program has a capability that a container may not grant; a copy is without it.
        REQUIRE(QFile::copy("/usr/bin/kwin_wayland", m_folder.filePath("kwin_wayland")));
        QFile report(m_folder.filePath("report")); // KWin starts it with the variables of its session
        REQUIRE(report.open(QIODevice::WriteOnly));
        report.write(("#!/bin/sh\necho \"$DISPLAY $XAUTHORITY\" > " + m_folder.path() + "/part\nmv " + m_folder.path() + "/part "
                      + m_folder.path() + "/display\n").toUtf8());
        report.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        report.close();

        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert("KWIN_COMPOSE", "Q");
        environment.insert("QT_QPA_PLATFORM", "offscreen");
        environment.insert("XDG_RUNTIME_DIR", m_folder.path());
        environment.remove("DISPLAY");
        m_process.setProcessEnvironment(environment);
        m_process.setProcessChannelMode(QProcess::MergedChannels);
        m_process.start(m_folder.filePath("kwin_wayland"), {"--virtual", "--no-lockscreen", "--no-global-shortcuts", "--socket", "clip-kwin",
                                                            "--xwayland", m_folder.filePath("report")});
        const bool isReady = eventually([&] { return QFile::exists(m_folder.filePath("display")); }, 20'000);
        INFO(m_process.readAll().toStdString());
        REQUIRE(isReady);
        QFile display(m_folder.filePath("display"));
        REQUIRE(display.open(QIODevice::ReadOnly));
        const QByteArrayList parts = display.readAll().trimmed().split(' ');
        m_x11Display = parts.first();
        m_x11Authority = parts.value(1);
        REQUIRE_FALSE(m_x11Display.isEmpty());
        for (const char* name : changed)
            m_before[name] = qEnvironmentVariableIsSet(name) ? std::optional(qgetenv(name)) : std::nullopt;
        useWayland();
    }
    ~KWin()
    {
        for (const auto& [name, value] : m_before)
            value ? qputenv(name, *value) : qunsetenv(name);
        m_process.terminate();
        if (!m_process.waitForFinished(5'000))
            m_process.kill();
        m_process.waitForFinished();
    }

    // What the programs started from now on are.
    void useWayland() const
    {
        qputenv("WAYLAND_DISPLAY", QFile::encodeName(m_folder.filePath("clip-kwin")));
        useX11(); // as in a real session, where Wayland programs can reach both
        qputenv("QT_QPA_PLATFORM", "wayland");
    }
    void useX11() const
    {
        qputenv("QT_QPA_PLATFORM", "xcb");
        qputenv("DISPLAY", m_x11Display);
        qputenv("XAUTHORITY", m_x11Authority);
    }

private:
    static constexpr const char* changed[] = {"WAYLAND_DISPLAY", "QT_QPA_PLATFORM", "DISPLAY", "XAUTHORITY"};
    QTemporaryDir m_folder;
    QProcess m_process;
    QByteArray m_x11Display;
    QByteArray m_x11Authority;
    std::map<const char*, std::optional<QByteArray>> m_before;
};

} // namespace

TEST_CASE("KDE Wayland with the older protocol")
{
    const KWin kwin;
    ClipRecording reading;
    const Offering text({"--text", "from Wayland"});
    reading.wait(1);
    CHECK(reading.newest().summary.title == u"from Wayland");
    const Offering picture({"--png", "40x30"});
    reading.wait(2);
    CHECK(reading.newest().summary.imageSize == QSize(40, 30));

    kwin.useX11();
    const Offering x11Text({"--text", "from X11"});
    reading.wait(3);
    CHECK(reading.newest().summary.title == u"from X11");
    const Offering x11Picture({"--png", "50x30"});
    reading.wait(4);
    CHECK(reading.newest().summary.imageSize == QSize(50, 30));
    CHECK(reading.listed().size() == 4);
    CHECK(reading.problems.isEmpty());
}

TEST_CASE("Password on Wayland")
{
    const KWin kwin;
    ClipRecording reading;
    Offering password({"--text", "hunter2", "--mark", "secret"});
    reading.wait(1);
    CHECK(password.requests() == QByteArrayList{"x-kde-passwordManagerHint"});
    CHECK(reading.results.first() == ReadingResult::KeptOut);
    CHECK(reading.listed().isEmpty());
    reading.killRecorder(); // the next one finds it on the clipboard
    CHECK(password.requests().size() == 1);
    CHECK(reading.listed().isEmpty());
}

TEST_CASE("Password of an X11 program on Wayland")
{
    const KWin kwin; // up to version 6.5 it does not pass the mark on
    ClipRecording reading;
    const auto resultsAre = [&](int count) { return eventually([&] { return reading.results.size() == count; }, 10'000); };
    kwin.useX11();
    Offering password({"--text", "hunter2", "--mark", "secret"});
    REQUIRE(resultsAre(1));
    CHECK(password.requests() == QByteArrayList{"x-kde-passwordManagerHint"});
    CHECK(reading.results.last() == ReadingResult::KeptOut);
    kwin.useWayland();
    reading.killRecorder(); // the next one finds it on the clipboard
    QTest::qWait(500);
    CHECK_FALSE(password.requests().contains("text/plain;charset=utf-8"));
    CHECK(reading.listed().isEmpty());

    // The X11 program still has the clipboard of the X11 programs, but this copy is not its own.
    const Offering next({"--text", "next"});
    REQUIRE(eventually([&] { return reading.titles() == QStringList{"next"}; }));

    kwin.useX11();
    Offering unreadable({"--text", "hunter3", "--mark", "secret", "--silent", "x-kde-passwordManagerHint"});
    QTest::qWait(2'500);
    CHECK_FALSE(unreadable.requests().contains("text/plain;charset=utf-8"));
    CHECK(reading.titles() == QStringList{"next"});
    const Offering ordinary({"--text", "no secret", "--mark", "public"});
    REQUIRE(eventually([&] { return reading.titles().value(0) == u"no secret"; }));
    CHECK(reading.listed().size() == 2);
}

TEST_CASE("Content kept out stays out on Wayland")
{
    const KWin kwin;
    ClipRecording reading;
    reading.recording->setPaused(true);
    QTest::qWait(200);
    Offering offer({"--text", "copied during the pause"});
    QTest::qWait(300);
    reading.recording->setPaused(false);
    QTest::qWait(300);
    reading.killRecorder();
    CHECK(offer.requests().isEmpty());
    CHECK(reading.listed().isEmpty());

    const Offering next({"--text", "next"});
    REQUIRE(eventually([&] { return reading.titles() == QStringList{"next"}; }));
}

TEST_CASE("Content present at the start on Wayland")
{
    const KWin kwin;
    Offering present({"--text", "before the start"});
    ClipRecording reading;
    reading.wait(1);
    CHECK(reading.titles() == QStringList{"before the start"});
    const qsizetype requests = present.requests().size();
    reading.killRecorder();
    QTest::qWait(500);
    CHECK(reading.titles() == QStringList{"before the start"});
    CHECK(present.requests().size() <= 2 * requests); // looked at once more, to find out whether it is new

    const Offering next({"--text", "after the start"});
    REQUIRE(eventually([&] { return reading.titles().value(0) == u"after the start"; }));
    CHECK(reading.listed().size() == 2);
}

TEST_CASE("Copies in quick succession on Wayland")
{
    const KWin kwin;
    ClipRecording reading;
    Offering offer({"--text", "text", "--rapid", "10", "300"});
    REQUIRE(eventually([&] { return offer.offers() == 10 && reading.titles().size() == 10; }, 10'000));
    CHECK(reading.titles().first() == u"text 10");
}

TEST_CASE("Programs that do not answer on Wayland")
{
    const KWin kwin;
    ClipRecording reading;
    {
        const Offering silent({"--text", "never", "--silent", "text/plain;charset=utf-8"});
        REQUIRE(eventually([&] { return reading.problems.contains(ProblemKind::NoAnswer); }, 20'000));
    }
    const Offering next({"--text", "next"});
    REQUIRE(eventually([&] { return reading.titles().value(0) == u"next"; }, 10'000));
}
