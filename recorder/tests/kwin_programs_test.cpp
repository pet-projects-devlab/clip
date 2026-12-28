#include "kwin_programs.hpp"
#include "offer.hpp"
#include "played_kwin.hpp"

#include <QDir>
#include <QElapsedTimer>
#include <QSemaphore>
#include <QTemporaryDir>

#include <fcntl.h>
#include <unistd.h>

#include <mutex>

using namespace clip;
using namespace clip::recorder;
using namespace clip::test;
using namespace std::chrono_literals;

namespace {

constexpr auto now = [] { return std::chrono::steady_clock::now(); };

// KWinPrograms with a KWin that the test plays.
class Programs {
public:
    explicit Programs(qint64 compositor = QCoreApplication::applicationPid(), int firstReportMs = 1'000)
    {
        qputenv("XDG_RUNTIME_DIR", QFile::encodeName(m_runtime.path()));
        KWinPrograms::Times times;
        times.loadAgainMs = 20;
        times.reportMs = 200;
        times.firstReportMs = firstReportMs;
        programs = std::make_unique<KWinPrograms>(compositor, times, [this](bool isWorking) {
            const std::scoped_lock lock(m_mutex);
            m_told << isWorking;
        });
    }
    [[nodiscard]] bool isReady() const { return eventually([&] { return programs->isWorking(); }); }
    // Of a copy that is made now.
    FoundProgram find() const { return programs->ask(now())(FirstReport::NotAwaited); }
    // The same, but as when programs are excluded.
    FoundProgram findPatiently() const { return programs->ask(now())(FirstReport::Awaited); }
    // What the listener was told.
    QList<bool> told() const
    {
        const std::scoped_lock lock(m_mutex);
        return m_told;
    }
    QString script() const { return m_runtime.filePath("clip/source.js"); }

private:
    QTemporaryDir m_runtime;
    mutable std::mutex m_mutex;
    QList<bool> m_told;

public:
    std::unique_ptr<KWinPrograms> programs;
};

const Program kate{"org.kde.kate", "org.kde.kate"}, firefox{"firefox", "firefox"}; // no desktop entries are installed here

} // namespace

TEST_CASE("Late report of the active window")
{
    PlayedKWin kwin;
    const Programs test;
    REQUIRE(test.isReady());
    kwin.activate("org.kde.kate");
    QTest::qWait(700);
    REQUIRE(test.find().program == kate);

    // The thread that takes the reports is held up, the next window is active, and then the copy is noticed.
    QSemaphore isHeld;
    test.programs->occupy([&] {
        isHeld.release();
        QThread::msleep(60);
    });
    isHeld.acquire();
    kwin.activate("firefox");
    const FoundProgram found = test.find();
    CHECK_FALSE(found.program == kate);
    CHECK(found.possible.contains("firefox"));

    // KWin's own main thread is busy: what it has sent before the copy still comes before the answer to the Ping.
    for (int i = 0; i < 20; ++i) {
        kwin.activate(i % 2 == 0 ? "org.kde.kate" : "firefox", 5ms);
        CHECK_FALSE(test.find().program == (i % 2 == 0 ? firefox : kate));
    }
}

TEST_CASE("Reports from others are refused")
{
    PlayedKWin kwin;
    const Programs test;
    REQUIRE(test.isReady());
    kwin.activate("org.kde.kate");
    QTest::qWait(700);

    QDBusConnection other = QDBusConnection::connectToBus(QDBusConnection::SessionBus, "stranger");
    QDBusMessage call = QDBusMessage::createMethodCall(kwin.receiver(), "/org/clip/ActiveWindow", "org.clip.ActiveWindow", "Report");
    call << "window" << "evil" << "" << "false" << "false" << "0" << "false";
    CHECK(other.call(call).errorName() == u"org.freedesktop.DBus.Error.AccessDenied");
    QDBusConnection::disconnectFromBus("stranger");
    CHECK(test.find().program == kate);
    CHECK(test.find().possible == QStringList{"org.kde.kate"});

    // A text that no program would report counts as none.
    kwin.activate(QString(201, u'x'));
    QTest::qWait(700);
    CHECK_FALSE(test.find().program);
}

TEST_CASE("KWin of another session")
{
    PlayedKWin kwin;
    const Programs test(1); // that shows this session
    QTest::qWait(500);
    CHECK(kwin.calls().isEmpty());
    CHECK_FALSE(test.programs->isWorking());
    CHECK_FALSE(test.find().program);
    CHECK(test.find().possible.isEmpty());
}

TEST_CASE("KWin is replaced")
{
    const Programs test;
    CHECK_FALSE(test.find().program); // there is none yet
    auto kwin = std::make_unique<PlayedKWin>();
    REQUIRE(test.isReady());
    kwin->activate("org.kde.kate");
    QTest::qWait(700);
    REQUIRE(test.find().program == kate);

    kwin.reset();
    REQUIRE(eventually([&] { return !test.programs->isWorking(); }));
    CHECK_FALSE(test.find().program);
    kwin = std::make_unique<PlayedKWin>();
    REQUIRE(test.isReady());
    CHECK(kwin->calls().count("loadScript clip-source") == 1);
    kwin->activate("firefox");
    QTest::qWait(700);
    CHECK(test.find().program == firefox);

    // It goes during each step, and the next one is asked all the same.
    for (const char* step : {"unloadScript", "loadScript", "run"}) {
        INFO(step);
        kwin.reset();
        REQUIRE(eventually([&] { return !test.programs->isWorking(); }));
        kwin = std::make_unique<PlayedKWin>(PlayedKWin::Behaviour{.silentAt = step});
        REQUIRE(eventually([&] { return std::ranges::any_of(kwin->calls(), [&](const QString& call) { return call.startsWith(step); }); }));
        kwin.reset();
        kwin = std::make_unique<PlayedKWin>();
        REQUIRE(test.isReady());
    }
}

TEST_CASE("Script cannot be loaded")
{
    const auto errors = [](PlayedKWin& kwin, int count) {
        // The process's own error output, which nobody else writes to meanwhile.
        const QTemporaryDir folder;
        const QString path = folder.filePath("errors");
        std::fflush(stderr);
        const int before = ::dup(2), file = ::open(QFile::encodeName(path).constData(), O_CREAT | O_WRONLY, 0600);
        ::dup2(file, 2);
        {
            const Programs test;
            CHECK(eventually([&] { return kwin.calls().count("loadScript clip-source") == count; }));
            QTest::qWait(700);
            CHECK(kwin.calls().count("loadScript clip-source") == count);
            CHECK_FALSE(test.programs->isWorking());
            CHECK_FALSE(test.find().program);
            CHECK_FALSE(QFile::exists(test.script()));
        }
        std::fflush(stderr);
        ::dup2(before, 2);
        ::close(before);
        ::close(file);
        return bytesOf(path);
    };
    SECTION("the name is never free")
    {
        PlayedKWin kwin({.refusals = 1'000});
        const QByteArray said = errors(kwin, 6); // once, and five times again
        CHECK(said.count('\n') == 1);
        CHECK(said.startsWith("clip-recorder: "));
    }
    SECTION("the call is refused")
    {
        PlayedKWin kwin({.failsToLoad = true});
        CHECK(errors(kwin, 1).count('\n') == 1);
    }
    SECTION("it never reports")
    {
        PlayedKWin kwin({.runs = PlayedKWin::Runs::Never});
        CHECK(errors(kwin, 2).count('\n') == 1);
        CHECK(kwin.calls().contains("start"));
    }
}

TEST_CASE("Script that is loaded with difficulties")
{
    SECTION("the name is free after a moment")
    {
        PlayedKWin kwin({.refusals = 2});
        const Programs test;
        REQUIRE(test.isReady());
        CHECK(kwin.calls().count("loadScript clip-source") == 3);
    }
    SECTION("its number belongs to another script, so only start runs it")
    {
        PlayedKWin kwin({.runs = PlayedKWin::Runs::AtStart});
        const Programs test;
        REQUIRE(eventually([&] { return kwin.calls().contains("run"); }));
        CHECK(QFile::exists(test.script())); // start has to read it
        REQUIRE(test.isReady());
        CHECK(kwin.calls().contains("start"));
        CHECK(eventually([&] { return !QFile::exists(test.script()); }));
    }
    SECTION("it is there for its owner only, and goes with the first report")
    {
        PlayedKWin kwin;
        const Programs test;
        REQUIRE(test.isReady());
        CHECK(kwin.permissions() == (QFile::ReadOwner | QFile::WriteOwner | QFile::ReadUser | QFile::WriteUser));
        CHECK_FALSE(QFile::exists(test.script()));
        CHECK(kwin.script().contains("workspace.windowActivated.connect(report)"));
        // The title is only compared; it is in no call to Clip.
        const QByteArray script = kwin.script();
        const qsizetype call = script.indexOf("callDBus("), end = script.indexOf(");", call);
        REQUIRE((call >= 0 && end > call && script.count("callDBus(") == 1));
        CHECK_FALSE(script.sliced(call, end - call).contains("caption"));
    }
}

TEST_CASE("Script is unloaded at the end in time")
{
    SECTION("while it works")
    {
        PlayedKWin kwin;
        Programs test;
        REQUIRE(test.isReady());
        test.programs.reset();
        CHECK(kwin.calls().last() == "unloadScript clip-source");
    }
    SECTION("while it is being loaded and KWin does not answer")
    {
        PlayedKWin kwin({.silentAt = "loadScript"});
        Programs test;
        REQUIRE(eventually([&] { return kwin.calls().contains("loadScript clip-source"); }));
        QElapsedTimer clock;
        clock.start();
        test.programs.reset();
        CHECK(clock.elapsed() < 400);
        CHECK_FALSE(QFile::exists(test.script()));
    }
}

TEST_CASE("Possible programs without an answer in time")
{
    PlayedKWin kwin;
    const Programs test;
    REQUIRE(test.isReady());
    kwin.activate("org.kde.kate");
    QTest::qWait(700);
    test.programs->occupy([] { QThread::msleep(300); }); // no answer can be taken
    QElapsedTimer clock;
    clock.start();
    const FoundProgram found = test.find();
    CHECK(clock.elapsed() < 200);
    CHECK_FALSE(found.program);
    CHECK(found.possible == QStringList{"org.kde.kate"});
}

TEST_CASE("First report of KWin is waited for")
{
    QElapsedTimer clock;
    SECTION("it comes in time")
    {
        PlayedKWin kwin;
        kwin.activate("org.kde.kate");
        clock.start();
        const Programs test(QCoreApplication::applicationPid(), 5'000);
        test.programs->occupy([] { QThread::msleep(300); }); // so late the script is loaded
        const FoundProgram found = test.findPatiently();
        CHECK(clock.elapsed() >= 300);
        CHECK(clock.elapsed() < 3'000);
        CHECK(found.possible == QStringList{"org.kde.kate"});
        CHECK_FALSE(found.program); // it may have become active only after the copy
        CHECK(eventually([&] { return test.told() == QList{true}; }));
    }
    SECTION("it does not come")
    {
        const PlayedKWin kwin({.runs = PlayedKWin::Runs::Never});
        clock.start();
        const Programs test(QCoreApplication::applicationPid(), 500);
        CHECK_FALSE(test.find().program); // nothing is excluded: no waiting
        CHECK(clock.elapsed() < 400);
        const FoundProgram found = test.findPatiently();
        CHECK(clock.elapsed() >= 500);
        CHECK(clock.elapsed() < 2'000);
        CHECK_FALSE(found.program);
        CHECK(found.possible.isEmpty());

        clock.start(); // later copies are not held up
        CHECK(test.findPatiently().possible.isEmpty());
        CHECK(clock.elapsed() < 200);
        CHECK(test.told().isEmpty());
    }
    SECTION("KWin goes after it, and comes again")
    {
        auto kwin = std::make_unique<PlayedKWin>();
        const Programs test(QCoreApplication::applicationPid(), 60'000);
        REQUIRE(test.isReady());
        kwin.reset();
        REQUIRE(eventually([&] { return test.told() == QList{true, false}; }));
        clock.start();
        CHECK_FALSE(test.findPatiently().program);
        CHECK(clock.elapsed() < 1'000);
        kwin = std::make_unique<PlayedKWin>();
        CHECK(eventually([&] { return test.told() == QList{true, false, true}; }));
    }
}
