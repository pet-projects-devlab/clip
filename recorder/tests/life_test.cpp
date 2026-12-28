#include "running_clip.hpp"

#include <catch2/generators/catch_generators.hpp>

#include <QDirIterator>
#include <QStandardPaths>

using namespace clip;
using namespace clip::test;

TEST_CASE("Copies while Clip is gone")
{
    RunningClip clip;
    const qint64 before = QDateTime::currentMSecsSinceEpoch();
    killProcess(clip.clips().value(0));
    REQUIRE(eventually([&] { return clip.clips().isEmpty(); }));
    const Offering first({"--text", "one"}), second({"--text", "two"}), third({"--text", "three"});
    QTest::qWait(100); // the recorder may notice the last one a moment after it is offered; Clip is back only after a second
    const qint64 after = QDateTime::currentMSecsSinceEpoch();
    CHECK(clip.has({"three", "two", "one"}, 10'000));
    CHECK(clip.clips().size() == 1);
    QTest::qWait(300);
    CHECK(clip.titles().size() == 3); // once each
    Database db(clip.history(), SQLITE_OPEN_READWRITE);
    CHECK(db.number("SELECT min(last_copied_at) FROM entry") >= before);
    CHECK(db.number("SELECT max(last_copied_at) FROM entry") <= after);
}

TEST_CASE("Recorder is killed")
{
    RunningClip clip;
    CHECK(clip.records("before"));
    const qint64 killed = clip.recorders().value(0);
    killProcess(killed);
    CHECK(eventually([&] { return clip.isRecording() && !clip.recorders().contains(killed); }, 3'000));
    CHECK(clip.records("after"));
    CHECK(clip.titles() == QStringList{"after", "before"});
}

TEST_CASE("Clip is killed")
{
    RunningClip clip;
    const QList<qint64> recorder = clip.recorders();
    const qint64 killed = clip.clips().value(0);
    killProcess(killed);
    CHECK(eventually([&] { return clip.isRecording() && !clip.clips().contains(killed); }, 3'000));
    CHECK(windowsOf(clip.clips().value(0)) == 0);
    CHECK(clip.records("after"));
    CHECK(clip.clips().size() == 1);
    CHECK(clip.recorders() == recorder);
    for (const qint64 pid : clip.clips() + recorder)
        CHECK(bytesOf(QStringLiteral("/proc/%1/limits").arg(pid)).contains("Max core file size        1 "));
}

TEST_CASE("Recorder keeps crashing")
{
    RunningClip clip;
    for (int i = 1; i <= 4; ++i) {
        INFO("killed for time " << i);
        const qint64 killed = clip.recorders().value(0);
        killProcess(killed);
        const bool isBack = eventually([&] { return clip.isRecording() && !clip.recorders().contains(killed); }, 3'000);
        CHECK(isBack == (i <= 3));
    }
    CHECK(clip.recorders().isEmpty());
    CHECK(clip.clips().size() == 1); // and the window can say it
}

TEST_CASE("Quitting saves waiting copies")
{
    RunningClip clip(RunningClip::Quitting);
    REQUIRE(clip.records("before"));
    Database other(clip.history(), SQLITE_OPEN_READWRITE);
    other.exec("BEGIN IMMEDIATE");
    Offering offer({"--text", "waits"});
    REQUIRE(eventually([&] { return offer.requests().size() == 1; }));
    QTest::qWait(200);
    clip.process.write("q");
    QTest::qWait(2'000);
    CHECK(clip.clips().size() == 1);
    other.exec("ROLLBACK");
    CHECK(clip.haveEnded(5'000));
    CHECK(clip.titles() == QStringList{"waits", "before"});
    CHECK(clip.process.exitCode() == 0);
    CHECK(clip.errors() == "");
}

TEST_CASE("Quitting with a blocked history")
{
    RunningClip clip(RunningClip::Quitting);
    REQUIRE(clip.records("before"));
    Database other(clip.history(), SQLITE_OPEN_READWRITE);
    other.exec("BEGIN IMMEDIATE");
    Offering offer({"--text", "unique words", "--rapid", "2", "100"});
    REQUIRE(eventually([&] { return offer.requests().size() == 2; }));
    QTest::qWait(200);
    clip.process.write("q");
    CHECK(clip.haveEnded(10'000));
    CHECK(clip.process.exitCode() == 0);
    CHECK(clip.errors() == "clip: 2 copies could not be saved\n");
}

TEST_CASE("Start without a window")
{
    // As a package does it.
    const QTemporaryDir root;
    QProcess install;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert("DESTDIR", root.path());
    install.setProcessEnvironment(environment);
    install.start(CLIP_CMAKE, {"--install", CLIP_BUILD, "--prefix", "/usr"});
    REQUIRE(install.waitForFinished());
    REQUIRE(install.exitCode() == 0);
    QString entry, application;
    for (QDirIterator files(root.path(), {"org.clip.Clip.desktop"}, QDir::Files, QDirIterator::Subdirectories); files.hasNext();) {
        const QString file = files.next();
        (file.contains("/xdg/autostart/") ? entry : application) = file;
    }
    REQUIRE_FALSE(entry.isEmpty());
    REQUIRE_FALSE(application.isEmpty());
    const auto commands = [](const QString& file) {
        QStringList result;
        for (const QByteArray& line : bytesOf(file).split('\n')) {
            if (line.startsWith("Exec="))
                result << QString::fromUtf8(line.sliced(5));
        }
        return result;
    };
    // KWin compares the whole path with that of the running program.
    const QString program = commands(application).value(0);
    CHECK((program.startsWith('/') && program.endsWith("/bin/clip")));
    CHECK(commands(application) == QStringList{program, program + " --quick"});
    CHECK(commands(entry) == QStringList{program + " --background"});
    if (const QString validator = QStandardPaths::findExecutable("desktop-file-validate"); !validator.isEmpty())
        CHECK(QProcess::execute(validator, {entry, application}) == 0);

    RunningClip clip(RunningClip::Real, {}, root.path() + "/usr/bin");
    CHECK(windowsOf(clip.clips().value(0)) == 0);
    QProcess again;
    again.setProcessEnvironment(clip.environment);
    again.start(clip.clipProgram(), {"--background"});
    CHECK(eventually([&] { return again.state() == QProcess::NotRunning; }));
    CHECK(again.exitCode() == 0);
    CHECK(again.readAllStandardError() == "");
    CHECK(clip.isRecording());
    CHECK(clip.records("text"));
    QTest::qWait(200);
    CHECK(windowsOf(clip.clips().value(0)) == 0);
}

TEST_CASE("End of the session is not a crash")
{
    SECTION("both are asked to terminate")
    {
        const int signal = GENERATE(SIGTERM, SIGHUP);
        RunningClip clip;
        REQUIRE(clip.records("text"));
        for (const qint64 pid : clip.clips() + clip.recorders())
            killProcess(pid, signal);
        CHECK(clip.haveEnded(4'000));
        CHECK(clip.process.exitCode() == 0);
        CHECK(clip.titles() == QStringList{"text"});
    }
    SECTION("the display goes away")
    {
        QProcess display;
        display.start("Xvfb", {"-displayfd", "1"});
        REQUIRE(eventually([&] { return display.canReadLine(); }));
        RunningClip clip(RunningClip::Real, {"DISPLAY=:" + QString::fromUtf8(display.readLine()).trimmed()});
        display.kill();
        CHECK(clip.haveEnded(4'000));
        display.waitForFinished();
    }
}

TEST_CASE("Content put back at the login")
{
    // As Plasma does it: without a mark, sometimes before and sometimes after Clip starts.
    const QString kde = "XDG_CURRENT_DESKTOP=KDE";
    const auto restart = [](RunningClip& clip) {
        for (const qint64 pid : clip.clips() + clip.recorders())
            ::kill(static_cast<pid_t>(pid), SIGKILL);
        clip.process.waitForFinished();
        REQUIRE(eventually([&] { return (clip.clips() + clip.recorders()).isEmpty(); }));
        clip.start();
    };
    SECTION("before Clip starts, and it stays out")
    {
        Offering restored({"--text", "from the session before"});
        RunningClip clip(RunningClip::Real, {kde});
        QTest::qWait(500);
        restart(clip);
        QTest::qWait(500);
        CHECK(restored.requests().isEmpty());
        CHECK(clip.titles().isEmpty());
        CHECK(clip.records("new")); // also within the 10 seconds
    }
    SECTION("after Clip has started, once")
    {
        RunningClip clip(RunningClip::Real, {kde});
        QTest::qWait(300);
        Offering restored({"--text", "from the session before"});
        QTest::qWait(500);
        CHECK(restored.requests().isEmpty());
        CHECK(clip.titles().isEmpty());
        CHECK(clip.records("new"));
    }
    SECTION("later than 10 seconds it is a copy")
    {
        RunningClip clip(RunningClip::Real, {kde, "CLIP_TEST_TIMES=login=500"});
        QTest::qWait(1'000);
        CHECK(clip.records("first copy"));
    }
    SECTION("not after a restart in the same session")
    {
        RunningClip clip(RunningClip::Real, {kde});
        restart(clip);
        CHECK(clip.records("first copy"));
    }
    SECTION("not on another desktop")
    {
        RunningClip clip(RunningClip::Real, {"XDG_CURRENT_DESKTOP=XFCE"});
        CHECK(clip.records("first copy"));
    }
}

TEST_CASE("Erasing goes on after a restart")
{
    RunningClip clip;
    CHECK(clip.records("stays"));
    clip.end();
    {
        const auto store = valueOf(HistoryStore::open(clip.history())).store;
        for (int i = 0; i < 180; ++i)
            REQUIRE(store->add(textCopy(QStringLiteral("secret %1 ").arg(i) + QString(50'000, u'x'))));
        REQUIRE(valueOf(store->hide(valueOf(store->inRange({.toMs = 2})), HistoryStore::Reason::Clearing)) == 180);
    }
    const auto left = [&] {
        Database db(clip.history(), SQLITE_OPEN_READWRITE);
        sqlite3_busy_timeout(db.handle(), 5'000);
        return db.number("SELECT count(*) FROM entry WHERE deletion IS NOT NULL");
    };
    {
        Database other(clip.history(), SQLITE_OPEN_READWRITE);
        other.exec("BEGIN IMMEDIATE"); // else all may be erased before the kill
        clip.start();
        killProcess(clip.clips().value(0)); // the recorder starts it again
        CHECK(left() == 180);
    }
    REQUIRE(eventually([&] { return clip.isRecording(); }, 10'000));
    CHECK(clip.titles() == QStringList{"stays"});
    CHECK(eventually([&] { return left() == 0; }, 30'000));
    const auto isGone = [&] {
        const QDir folder = QFileInfo(clip.history()).dir();
        for (const QString& name : folder.entryList(QDir::Files | QDir::Hidden)) {
            QFile file(folder.filePath(name));
            if (!file.open(QIODevice::ReadOnly) || file.readAll().contains("secret")) // one may just have gone: look again
                return false;
        }
        return true;
    };
    CHECK(eventually(isGone, 10'000));
    CHECK(clip.titles() == QStringList{"stays"});
}
