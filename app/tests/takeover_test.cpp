#include "running_clip.hpp"

#include <catch2/generators/catch_generators.hpp>

#include <QClipboard>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeData>

#include <csignal>
#include <cstdio>

#include <sys/stat.h>

using namespace clip;
using namespace clip::test;

namespace {

const QString updateNotice = QStringLiteral("Clip обновлён. Новая версия запустится, когда вы закроете это окно.");

// Clip, the installed version of which can be replaced while it runs. What takes 30 s and more in life takes parts of a
// second here. The new version is another build of both programs with another number.
class Installed {
public:
    explicit Installed(const QString& times = {}, const QStringList& settings = {})
        : clip(RunningClip::Quitting,
               QStringList{"CLIP_TEST_TIMES=" + (times.isEmpty() ? times : times + ',') // the first of a name counts
                               + "files-look=100,files-settle=600,take-over=100,check=2000,quiet=100",
                           "LANGUAGE=ru", "LC_ALL=ru_RU.UTF-8"} + settings)
    {}

    QString folder() const { return QFileInfo(clip.clipProgram()).path(); }

    // As a package manager does it: the new file is renamed over the old one.
    void put(const QString& source, const QString& target) const
    {
        const QString temporary = folder() + "/new-file";
        REQUIRE(QFile::copy(source, temporary));
        REQUIRE(::chmod(QFile::encodeName(temporary), 0755) == 0);
        REQUIRE(::rename(QFile::encodeName(temporary), QFile::encodeName(target)) == 0);
    }
    void update() const
    {
        put(QStringLiteral(CLIP_NEXT), clip.clipProgram());
        put(QStringLiteral(CLIP_NEXT_RECORDER), clip.recorderProgram());
    }
    void remove() const
    {
        for (const QString& file : {clip.clipProgram(), clip.recorderProgram(), folder() + "/../share/applications/org.clip.Clip.desktop"})
            REQUIRE(QFile::remove(file));
    }
    // A new version of clip that is a script. It notes each of its calls in the file "calls".
    void updateToScript(const QByteArray& body, const QByteArray& interpreter = "/bin/sh") const
    {
        const QString file = folder() + "/script";
        QFile::remove(file);
        QFile script(file);
        REQUIRE(script.open(QIODevice::WriteOnly));
        script.write("#!" + interpreter + "\necho \"$1\" >> " + QFile::encodeName(folder()) + "/calls\n" + body + "\n");
        script.close();
        put(QStringLiteral(CLIP_NEXT_RECORDER), clip.recorderProgram());
        put(file, clip.clipProgram());
    }
    // For such a script: it takes long. The program has a file of its own, because other tests sleep beside this one.
    QByteArray sleep() const
    {
        if (!QFile::exists(folder() + "/sleep"))
            REQUIRE(QFile::copy(QFileInfo("/bin/sleep").canonicalFilePath(), folder() + "/sleep"));
        return "exec " + QFile::encodeName(folder()) + "/sleep 30";
    }
    bool isSleeping() const { return !processesOf(folder() + "/sleep").isEmpty(); }
    QByteArrayList calls() const
    {
        const QString file = folder() + "/calls";
        return QFile::exists(file) ? bytesOf(file).trimmed().split('\n') : QByteArrayList();
    }

    // The process of a version: the file of the old one has no name any more.
    bool isNew() const { return clip.isRecording(); }
    bool isOld() const { return clip.clips().isEmpty() && oldClips().size() == 1; }
    QList<qint64> oldClips() const { return processesOf(clip.clipProgram() + " (deleted)"); }
    QList<qint64> oldRecorders() const { return processesOf(clip.recorderProgram() + " (deleted)"); }
    [[nodiscard]] bool becomesNew(int ms = 15'000)
    {
        const bool isDone = eventually([&] { return isNew() && oldClips().isEmpty() && oldRecorders().isEmpty(); }, ms);
        if (!isDone)
            UNSCOPED_INFO("clip: " << clip.clips().size() << ", old: " << oldClips().size() << ", recorder: " << clip.recorders().size()
                                   << ", old: " << oldRecorders().size() << ", said: " << clip.errors().toStdString());
        return isDone;
    }
    // Whether the old version is still the one that runs after this time.
    [[nodiscard]] bool staysOld(int ms = 2'000) const
    {
        QTest::qWait(ms);
        return isOld() && oldRecorders().size() == 1 && clip.recorders().isEmpty();
    }

    // Lets the old version do something, and returns its state.
    QJsonObject tell(const QByteArray& command)
    {
        clip.process.readAllStandardOutput();
        clip.process.write(command + '\n');
        QByteArray answer;
        REQUIRE(eventually([&] {
            answer += clip.process.readAllStandardOutput();
            return answer.endsWith('\n');
        }));
        return QJsonDocument::fromJson(answer).object();
    }
    // Asks until it is so.
    template <class Condition>
    [[nodiscard]] bool shows(Condition condition, int ms = 5'000)
    {
        return eventually([&] { return condition(tell("state")); }, ms);
    }
    [[nodiscard]] bool showsNotice(const QString& notice, int ms = 5'000)
    {
        return shows([&](const QJsonObject& state) { return state["notices"].toArray().contains(notice); }, ms);
    }
    void openWindow()
    {
        tell("show");
        REQUIRE(shows([](const QJsonObject& state) { return state["windows"].toInt() == 1 && state["ready"].toBool(); }));
    }

    RunningClip clip;
};

} // namespace

TEST_CASE("Update while Clip is idle")
{
    Installed test;
    REQUIRE(test.clip.records("before"));
    test.update();
    REQUIRE(test.becomesNew());
    CHECK(windowsOf(test.clip.clips().value(0)) == 0);
    CHECK(bytesOf(QStringLiteral("/proc/%1/comm").arg(test.clip.clips().value(0))) == "clip\n");
    CHECK(test.clip.records("after"));
    QTest::qWait(300);
    CHECK(test.clip.titles() == QStringList{"after", "before"});
    CHECK_FALSE(test.clip.errors().contains("clip: "));
}

TEST_CASE("Clip is in use after an update")
{
    Installed test;
    REQUIRE(test.clip.records("one"));
    REQUIRE(test.clip.records("two"));
    SECTION("the main window")
    {
        test.openWindow();
        test.tell("search one");
        REQUIRE(test.shows([](const QJsonObject& state) { return state["ready"].toBool() && state["rows"].toInt() == 1; }));
        const QJsonObject before = test.tell("state");
        test.update();
        CHECK(test.showsNotice(updateNotice));
        CHECK(test.staysOld());
        CHECK(test.clip.records("three"));
        const QJsonObject now = test.tell("state");
        CHECK(now["windows"] == 1);
        CHECK(now["search"] == "one");
        CHECK(now["selected"] == before["selected"]);
        CHECK(now["rows"] == 1);
        CHECK(now["notices"].toArray().contains(updateNotice));
    }
    SECTION("the main window, minimised")
    {
        test.openWindow();
        test.tell("minimise");
        test.update();
        CHECK(test.staysOld());
    }
    SECTION("another window")
    {
        test.tell(GENERATE("quick", "settings"));
        REQUIRE(test.shows([](const QJsonObject& state) { return state["windows"].toInt() == 1; }));
        test.update();
        CHECK(test.staysOld());
    }
    test.clip.process.write("close\n");
    CHECK(test.becomesNew());
    CHECK(test.clip.records("after"));
}

TEST_CASE("Help window and a new version")
{
    Installed test;
    test.tell("help");
    REQUIRE(test.shows([](const QJsonObject& state) { return state["windows"].toInt() == 1; }));
    test.update();
    CHECK(test.staysOld());
    test.clip.process.write("close\n");
    CHECK(test.becomesNew());
}

TEST_CASE("Undo is running after an update")
{
    Installed test;
    REQUIRE(test.clip.records("stays"));
    REQUIRE(test.clip.records("goes"));
    test.openWindow();
    test.tell("key Del");
    REQUIRE(test.shows([](const QJsonObject& state) { return state["rows"].toInt() == 1; }));
    test.update();
    REQUIRE(test.showsNotice(updateNotice));
    CHECK(test.showsNotice("Запись удалена"));
    test.tell("minimise");
    CHECK(test.staysOld());
    CHECK(test.showsNotice("Запись удалена")); // it can still be undone
    test.clip.process.write("close\n"); // which ends the time for it
    CHECK(test.becomesNew());
    CHECK(test.clip.titles() == QStringList{"stays"});
}

TEST_CASE("New version does not start")
{
    const QByteArray failure = GENERATE("exit 1", "kill -SEGV $$", "exec sleep 30");
    INFO(failure.toStdString());
    Installed test("check=700");
    test.updateToScript(failure);
    REQUIRE(eventually([&] { return !test.calls().isEmpty(); }));
    CHECK(test.staysOld());
    CHECK(test.clip.records("recorded"));
    CHECK(test.calls() == QByteArrayList{"--check"}); // once
    test.update();
    CHECK(test.becomesNew());
    CHECK(test.clip.titles() == QStringList{"recorded"});
}

TEST_CASE("Start of the new version fails")
{
    Installed test;
    REQUIRE(test.clip.records("before"));
    // It loses its interpreter after the check.
    const QByteArray shell = QFile::encodeName(test.folder()) + "/sh";
    REQUIRE(QFile::copy(QFileInfo("/bin/sh").canonicalFilePath(), QFile::decodeName(shell)));
    const qint64 oldRecorder = test.clip.recorders().value(0);
    test.updateToScript("rm " + shell, shell);
    REQUIRE(eventually([&] { return !test.calls().isEmpty(); }));
    CHECK(eventually([&] {
        const QList<qint64> recorders = test.oldRecorders();
        return test.isOld() && recorders.size() == 1 && !recorders.contains(oldRecorder);
    }));
    CHECK(test.clip.records("after"));
    CHECK(test.staysOld());
    CHECK(test.calls() == QByteArrayList{"--check"});
    CHECK(bytesOf(QStringLiteral("/proc/%1/comm").arg(test.oldClips().value(0))) == "clip\n");
    CHECK(bytesOf(QStringLiteral("/proc/%1/comm").arg(test.oldRecorders().value(0))) == "clip-recorder\n");
    test.update(); // the next one is tried again
    CHECK(test.becomesNew());
    CHECK(test.clip.titles() == QStringList{"after", "before"});
}

TEST_CASE("Pause survives the update")
{
    Installed test;
    REQUIRE(test.clip.records("before"));
    test.tell("pause on");
    test.update();
    REQUIRE(test.becomesNew());
    Offering offer({"--text", "during the pause"});
    QTest::qWait(1'000);
    CHECK(offer.requests().isEmpty());
    CHECK(test.clip.titles() == QStringList{"before"});
}

TEST_CASE("Timed pause survives the update")
{
    Installed test;
    REQUIRE(test.clip.records("before"));
    test.tell("pause-minutes 60");
    const QString file = test.folder() + "/../runtime/clip/paused-until";
    const QByteArray end = bytesOf(file);
    REQUIRE_FALSE(end.isEmpty());
    test.update();
    REQUIRE(test.becomesNew());
    Offering offer({"--text", "during the pause"});
    QTest::qWait(1'000);
    CHECK(offer.requests().isEmpty());
    CHECK(test.clip.titles() == QStringList{"before"});
    CHECK(bytesOf(file) == end);
}

TEST_CASE("Copy from an excluded program survives the update")
{
    Installed test;
    REQUIRE(test.clip.records("before"));
    Offering offer({"--window", "org.keepassxc.KeePassXC", "--text", "hunter2", "--on-key"});
    QTest::qWait(500); // until its window is the active one
    offer.copy();
    QTest::qWait(300);
    REQUIRE(offer.requests().isEmpty());
    offer.rename("ordinary"); // so that the active window says nothing about it any more
    QTest::qWait(700);
    test.update();
    REQUIRE(test.becomesNew());
    QTest::qWait(1'000);
    CHECK(offer.requests().isEmpty());
    CHECK(test.clip.titles() == QStringList{"before"});
    offer.close();
    CHECK(test.clip.records("after"));
}

TEST_CASE("Refills stay out after an update")
{
    // Only after a copy that could not be read does Clip read what Klipper puts back, and only if nothing was kept out in this login.
    const bool isRead = GENERATE(true, false);
    INFO((isRead ? "nothing was kept out" : "an excluded copy"));
    Installed test({}, {"XDG_SESSION_ID=5"});
    REQUIRE(test.clip.records("before"));
    const QString note = test.folder() + "/../runtime/clip/refills-readable";
    REQUIRE(QFile::exists(note));
    if (!isRead) {
        Offering password({"--window", "org.keepassxc.KeePassXC", "--text", "hunter2", "--on-key"});
        QTest::qWait(500); // until its window is the active one
        password.copy();
        QTest::qWait(300);
        REQUIRE(password.requests().isEmpty());
        REQUIRE_FALSE(QFile::exists(note));
    }
    QTest::qWait(700); // until the excluded program counts no more
    test.update();
    REQUIRE(test.becomesNew());
    REQUIRE(test.clip.records("after"));

    const QString text = "text/plain;charset=utf-8";
    {
        Offering unread({"--text", "x", "--silent", text});
        REQUIRE(eventually([&] { return !unread.requests().isEmpty(); }));
        QTest::qWait(5'500); // Clip gives a silent program up after 4.5 s
    }
    QTest::qWait(100);
    Offering earlier({"--text", "hunter2", "--format", "application/x-kde-onlyReplaceEmpty=1"});
    QTest::qWait(1'000);
    CHECK(earlier.requests().contains(text.toUtf8()) == isRead);
    CHECK(test.clip.titles().contains("hunter2") == isRead);
}

TEST_CASE("Kept out content survives the update")
{
    Installed test;
    REQUIRE(test.clip.records("before"));
    Offering password({"--text", "hunter2", "--mark", "secret"});
    QTest::qWait(300);
    const auto requests = password.requests();
    test.update();
    REQUIRE(test.becomesNew());
    QTest::qWait(1'000);
    CHECK(password.requests() == requests); // the new version knows it from the old one, not from the mark
    CHECK(test.clip.titles() == QStringList{"before"});
    CHECK(test.clip.records("after"));
}

TEST_CASE("Copy just before the update")
{
    Installed test;
    REQUIRE(test.clip.records("before"));
    const qint64 oldRecorder = test.clip.recorders().value(0);
    test.update();
    REQUIRE(eventually([&] { return !test.oldRecorders().contains(oldRecorder); }, 15'000));
    REQUIRE(test.clip.recorders().isEmpty()); // the new one has not begun
    const Offering offer({"--text", "in the gap"});
    REQUIRE(test.becomesNew());
    CHECK(test.clip.has({"in the gap", "before"}));
    QTest::qWait(500);
    CHECK(test.clip.titles() == QStringList{"in the gap", "before"});
}

TEST_CASE("Deleted entry does not come back")
{
    Installed test;
    REQUIRE(test.clip.records("stays"));
    const Offering offer({"--text", "goes"});
    REQUIRE(test.clip.has({"goes", "stays"}));
    test.openWindow();
    test.tell("key Del");
    REQUIRE(test.shows([](const QJsonObject& state) { return state["rows"].toInt() == 1; }));
    test.tell("close");
    test.update();
    REQUIRE(test.becomesNew());
    QTest::qWait(1'000);
    CHECK(test.clip.titles() == QStringList{"stays"});
    CHECK(test.clip.records("after"));
}

TEST_CASE("Chosen entry is still on the clipboard")
{
    Installed test;
    {
        const Offering offer({"--text", "chosen", "--html", "<b>chosen</b>"});
        REQUIRE(test.clip.has({"chosen"}));
    }
    test.openWindow();
    test.update();
    REQUIRE(test.showsNotice(updateNotice));
    test.tell("key Ctrl+C");
    const auto offered = [] { return QGuiApplication::clipboard()->mimeData()->formats(); };
    REQUIRE(eventually([&] { return offered().contains("application/x-clip-entry"); }));
    test.tell("close");
    CHECK(test.staysOld());
    CHECK(offered().contains("text/html"));
    CHECK(QGuiApplication::clipboard()->text() == "chosen");
    const Offering other({"--text", "other"});
    CHECK(test.becomesNew());
    CHECK(test.clip.has({"other", "chosen"}));
}

TEST_CASE("Session ends during an update")
{
    Installed test("check=10000");
    REQUIRE(test.clip.records("before"));
    const qint64 clip = test.clip.clips().value(0), recorder = test.clip.recorders().value(0);
    SECTION("while the new version is checked")
    {
        test.updateToScript(test.sleep());
        REQUIRE(eventually([&] { return test.isSleeping(); }));
    }
    SECTION("while the new version waits")
    {
        test.openWindow();
        test.update();
        REQUIRE(test.showsNotice(updateNotice));
    }
    SECTION("while Clip makes room")
    {
        ::kill(pid_t(recorder), SIGSTOP); // it does not answer, so Clip has to wait
        test.update();
        REQUIRE(test.shows([](const QJsonObject& state) { return state["takingOver"].toBool(); }));
    }
    ::kill(pid_t(clip), SIGTERM);
    ::kill(pid_t(recorder), SIGTERM);
    ::kill(pid_t(recorder), SIGCONT);
    const auto isOver = [&] {
        return (test.clip.clips() + test.clip.recorders() + test.oldClips() + test.oldRecorders()).isEmpty();
    };
    CHECK(eventually(isOver, 5'000));
    QTest::qWait(1'500);
    CHECK(isOver());
    CHECK_FALSE(test.isSleeping()); // the check has ended, too
}

TEST_CASE("Files are replaced again during the check")
{
    Installed test("check=10000");
    test.updateToScript(test.sleep());
    REQUIRE(eventually([&] { return test.isSleeping(); }));
    test.update();
    CHECK(test.becomesNew(5'000));
    CHECK_FALSE(test.isSleeping());
}

TEST_CASE("Copy waits for a locked history during an update")
{
    Installed test;
    REQUIRE(test.clip.records("before"));
    const Offering offer({"--text", "waits"});
    {
        Database other(test.clip.history(), SQLITE_OPEN_READWRITE);
        sqlite3_busy_timeout(other.handle(), 5'000); // Clip may still be saving the first copy
        other.exec("BEGIN IMMEDIATE");
        const Offering last({"--text", "waits longer"});
        test.update();
        CHECK(test.staysOld());
        CHECK_FALSE(test.clip.titles().contains("waits longer"));
        other.exec("ROLLBACK");
        CHECK(test.becomesNew());
    }
    CHECK(test.clip.has({"waits longer", "waits", "before"}));
    QTest::qWait(500);
    CHECK(test.clip.titles() == QStringList{"waits longer", "waits", "before"});
}

TEST_CASE("Update with an unusable history")
{
    Installed test;
    REQUIRE(test.clip.records("before"));
    test.clip.end();
    const bool isNewer = GENERATE(true, false);
    if (isNewer) {
        Database(test.clip.history(), SQLITE_OPEN_READWRITE).exec("PRAGMA user_version = 99");
    } else {
        QFile history(test.clip.history());
        REQUIRE(history.open(QIODevice::WriteOnly));
        history.write(QByteArray(20'000, 'x'));
    }
    test.clip.process.start(test.clip.clipProgram(), {"--background"}); // the recorder may never come
    REQUIRE(eventually([&] { return test.clip.clips().size() == 1; }));
    test.update();
    CHECK(eventually([&] { return test.clip.clips().size() == 1 && test.oldClips().isEmpty(); }, 15'000));
    if (!isNewer)
        CHECK(test.clip.records("after"));
}

TEST_CASE("Pasting counts as use of Clip")
{
    Installed test;
    REQUIRE(test.clip.records("before"));
    const Offering offer({"--text", "present"});
    REQUIRE(test.clip.has({"present", "before"}));
    REQUIRE(test.shows([](const QJsonObject& state) { return !state["inUse"].toBool(); }));
    CHECK(test.tell("plain")["inUse"].toBool());
}

TEST_CASE("Recorder ends after an update")
{
    Installed test;
    REQUIRE(test.clip.records("one"));
    REQUIRE(test.clip.records("two"));
    test.openWindow();
    test.tell("search one");
    REQUIRE(test.shows([](const QJsonObject& state) { return state["ready"].toBool() && state["rows"].toInt() == 1; }));
    const QJsonObject before = test.tell("state");
    test.update();
    REQUIRE(test.showsNotice(updateNotice));
    const qint64 first = test.oldRecorders().value(0);
    REQUIRE(first > 0);
    ::kill(pid_t(first), SIGKILL);
    CHECK(eventually([&] { return test.oldRecorders().size() == 1 && !test.oldRecorders().contains(first); }, 3'000));
    CHECK(test.clip.recorders().isEmpty()); // that would be the new one
    CHECK(test.clip.records("three"));
    CHECK(bytesOf(QStringLiteral("/proc/%1/comm").arg(test.oldRecorders().value(0))) == "clip-recorder\n");
    const QJsonObject now = test.tell("state");
    for (const char* what : {"windows", "search", "selected", "rows"})
        CHECK(now[QLatin1StringView(what)] == before[QLatin1StringView(what)]);
}

TEST_CASE("Old recorder cannot start any more")
{
    Installed test;
    REQUIRE(test.clip.records("before"));
    test.openWindow();
    test.update();
    REQUIRE(test.showsNotice(updateNotice));
    const QString failure = QStringLiteral("Запись не работает: программа записи не запускается");
    CHECK(eventually([&] {
        for (const qint64 recorder : test.oldRecorders())
            ::kill(pid_t(recorder), SIGKILL);
        return test.tell("state")["recording"] == failure; // the tray has the same words
    }, 20'000));
    CHECK(test.showsNotice(failure + '.'));
    CHECK(test.showsNotice(updateNotice));
    test.clip.process.write("close\n");
    CHECK(test.becomesNew());
    CHECK(test.clip.records("after"));
}

TEST_CASE("Old recorder beside a new Clip")
{
    Installed test;
    REQUIRE(test.clip.records("before"));
    test.openWindow(); // else it takes over by itself
    test.update();
    REQUIRE(test.showsNotice(updateNotice));
    if (GENERATE(false, true)) { // one that was started from the file without a name
        const qint64 first = test.oldRecorders().value(0);
        ::kill(pid_t(first), SIGKILL);
        REQUIRE(eventually([&] { return test.oldRecorders().size() == 1 && !test.oldRecorders().contains(first); }));
        REQUIRE(test.clip.records("between"));
    }
    const int count = int(test.clip.titles().size());
    Database other(test.clip.history(), SQLITE_OPEN_READWRITE);
    other.exec("BEGIN IMMEDIATE");
    Offering offer({"--text", "unsaved"});
    REQUIRE(eventually([&] { return offer.requests().size() == 1; }));
    QTest::qWait(200);
    ::kill(pid_t(test.oldClips().value(0)), SIGKILL);
    REQUIRE(eventually([&] { return test.clip.clips().size() == 1; }));
    QTest::qWait(500);
    other.exec("ROLLBACK");
    CHECK(test.becomesNew());
    CHECK(eventually([&] { return test.clip.titles().value(0) == "unsaved"; }));
    QTest::qWait(700);
    CHECK(test.clip.titles().size() == count + 1);
    CHECK(test.clip.records("after"));
}

TEST_CASE("Clip is removed")
{
    Installed test("files-gone=1500");
    REQUIRE(test.clip.records("kept"));
    const bool isOpen = GENERATE(false, true);
    if (isOpen)
        test.openWindow();
    test.remove();
    CHECK(test.staysOld(700));
    CHECK(eventually([&] { return (test.oldClips() + test.oldRecorders()).isEmpty(); }, 10'000));
    QTest::qWait(1'000);
    CHECK((test.clip.clips() + test.clip.recorders() + test.oldClips() + test.oldRecorders()).isEmpty());
    CHECK(test.clip.titles() == QStringList{"kept"});
}

TEST_CASE("Files are missing during an update")
{
    Installed test("files-gone=6000");
    REQUIRE(test.clip.records("before"));
    test.remove();
    CHECK(test.clip.records("meanwhile"));
    CHECK(test.staysOld(3'000));
    test.update();
    CHECK(test.becomesNew());
    CHECK(test.clip.titles() == QStringList{"meanwhile", "before"});
}

TEST_CASE("Recorder ends while files are missing")
{
    Installed test;
    REQUIRE(test.clip.records("before"));
    test.remove();
    const qint64 first = test.oldRecorders().value(0);
    REQUIRE(first > 0);
    ::kill(pid_t(first), SIGKILL);
    CHECK(eventually([&] { return test.oldRecorders().size() == 1 && !test.oldRecorders().contains(first); }, 3'000));
    CHECK(test.clip.records("after"));
    CHECK(test.isOld());
}

TEST_CASE("Recorder gives up a reading after an update")
{
    Installed test("reading=1000,retry=300");
    REQUIRE(test.clip.records("before"));
    test.openWindow();
    test.update();
    REQUIRE(test.showsNotice(updateNotice));
    const Offering silent({"--text", "text", "--silent", "text/plain", "--seconds", "30"});
    QTest::qWait(6'000);
    CHECK(test.clip.recorders().isEmpty()); // never the new one beside the old Clip
    CHECK(test.clip.records("after"));
    CHECK(test.oldRecorders().size() == 1);
}

TEST_CASE("Recorder starts at once after an update")
{
    // A Clip that is started waits this long for a recorder that may still be running. After an update none can.
    Installed test("adopt=7000");
    test.update();
    CHECK(test.becomesNew(5'000));
    CHECK(test.clip.records("after"));
}

TEST_CASE("Update waits for a pause between copies")
{
    Installed test("quiet=3000");
    test.openWindow();
    test.update();
    REQUIRE(test.showsNotice(updateNotice));
    REQUIRE(test.clip.records("first"));
    test.clip.process.write("close\n");
    CHECK(test.staysOld(1'500));
    CHECK(test.clip.records("second"));
    CHECK(test.staysOld(1'500));
    CHECK(test.becomesNew());
    CHECK(test.clip.titles() == QStringList{"second", "first"});
}

TEST_CASE("Clip that answers late keeps its recorder")
{
    const bool isUpdate = GENERATE(false, true);
    INFO("after an update: " << isUpdate);
    Installed test("alone=300");
    REQUIRE(test.clip.records("before"));
    const qint64 first = test.clip.recorders().value(0);
    REQUIRE(first > 0);
    if (isUpdate)
        test.update();
    else
        ::kill(pid_t(first), SIGKILL);
    REQUIRE(eventually([&] {
        // While an old Clip is there, the new files are only being checked.
        return test.oldClips().isEmpty() && test.clip.clips().size() == 1 && test.clip.recorders().size() == 1 && !test.clip.recorders().contains(first);
    }, 15'000));
    const QList<qint64> recorder = test.clip.recorders();
    const auto clip = pid_t(test.clip.clips().value(0));
    // Before the recorder can have reached it, and for longer than Clip itself waits for the recorder's first word.
    REQUIRE(::kill(clip, SIGSTOP) == 0);
    QTest::qWait(6'000);
    CHECK(test.clip.recorders() == recorder);
    REQUIRE(::kill(clip, SIGCONT) == 0);
    CHECK(test.clip.records("after"));
    QTest::qWait(1'000); // a second recorder would have been started by now
    CHECK(test.clip.recorders() == recorder);
    CHECK(test.clip.isRecording());
    if (!isUpdate) {
        const QJsonObject state = test.tell("state");
        CHECK(state["recording"].toString() == u"Запись включена");
        CHECK(state["notices"].toArray().isEmpty());
    }
}
