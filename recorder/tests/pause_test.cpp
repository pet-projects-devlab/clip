#include "recording_fixture.hpp"
#include "recording_text.hpp"
#include "retention.hpp"

#include <catch2/generators/catch_generators.hpp>

using namespace clip;
using namespace clip::handover;
using namespace clip::test;

namespace {

constexpr qint64 minute = 60'000;

// Recording with clocks that the test sets.
class ClockedRecording : public ClipRecording {
public:
    ClockedRecording() : ClipRecording(Later)
    {
        settings.awakeMs = [this] { return awake; };
        settings.wallMs = [this] { return wall; };
        settings.pauseCheckMs = 50;
        start();
    }
    // The time goes on, and it has been looked at.
    void pass(qint64 ms)
    {
        awake += ms;
        wall += ms;
        QTest::qWait(200);
    }
    // In minutes from now, -1 without an end.
    qint64 left() const
    {
        const std::optional<QDateTime> end = recording->pausedUntil();
        return end ? (end->toMSecsSinceEpoch() - wall) / minute : -1;
    }
    QString endFile() const { return qEnvironmentVariable("XDG_RUNTIME_DIR") + "/clip/paused-until"; }

    qint64 awake = 5'000'000;
    qint64 wall = QDateTime(QDate(2026, 12, 27), QTime(23, 58)).toMSecsSinceEpoch();
};

} // namespace

TEST_CASE("Content kept out stays out")
{
    ClipRecording clip;
    SECTION("copied during a pause")
    {
        clip.recording->setPaused(true);
        Offering offer({"--text", "private"});
        QTest::qWait(300);
        clip.recording->setPaused(false);
        clip.killRecorder();
        CHECK(offer.requests().isEmpty());
        CHECK(clip.titles().isEmpty());
        const Offering next({"--text", "next"}); // the same formats
        CHECK(eventually([&] { return clip.titles() == QStringList{"next"}; }));
    }
    SECTION("copied during a pause, and both programs run again")
    {
        clip.recording->setPaused(true);
        auto offer = std::make_unique<Offering>(QStringList{"--text", "private"});
        QTest::qWait(300);
        clip.recording->setPaused(false);
        clip.stop();
        clip.start();
        QTest::qWait(300);
        CHECK(offer->requests().isEmpty());
        CHECK(clip.titles().isEmpty());
        offer = std::make_unique<Offering>(QStringList{"--text", "next"});
        REQUIRE(eventually([&] { return clip.titles() == QStringList{"next"}; }));
        clip.stop();
        offer = std::make_unique<Offering>(QStringList{"--text", "while Clip was away"}); // the pause is long over
        clip.start();
        CHECK(eventually([&] { return clip.titles() == QStringList{"while Clip was away", "next"}; }));
    }
    SECTION("deleted in the window")
    {
        const Offering offer({"--text", "deleted"});
        clip.wait(1);
        const qint64 id = clip.listed().first().id;
        bool isRemoved = false;
        clip.service->remove({id}, clip.service.get(), [&](const Result<qint64>& result) { isRemoved = result.ok(); });
        REQUIRE(eventually([&] { return isRemoved; }));
        clip.killRecorder();
        CHECK(clip.titles().isEmpty());
        CHECK(clip.recording->waitingCopies() == 0);
    }
    SECTION("a password whose mark was just being read")
    {
        Offering offer({"--text", "hunter2", "--silent", "x-kde-passwordManagerHint"});
        REQUIRE(eventually([&] { return clip.readings == 1; }));
        clip.killRecorder();
        CHECK(offer.requests() == QByteArrayList{"x-kde-passwordManagerHint"});
        CHECK(clip.titles().isEmpty());
    }
}

TEST_CASE("Nothing is read while paused")
{
    ClipRecording clip;
    clip.recording->setPaused(true);
    CHECK(clip.recording->isPaused());
    Offering paused({"--text", "private"});
    QTest::qWait(300);
    clip.recording->setPaused(false);
    CHECK_FALSE(clip.recording->isPaused());
    QTest::qWait(300);
    CHECK(paused.requests().isEmpty());
    const Offering offer({"--text", "another"});
    CHECK(eventually([&] { return clip.titles() == QStringList{"another"}; }));
}

TEST_CASE("Copies before the pause are saved")
{
    ClipRecording clip;
    Database other(clip.file.path(), SQLITE_OPEN_READWRITE);
    other.exec("BEGIN IMMEDIATE");
    const Offering first({"--text", "one"});
    REQUIRE(eventually([&] { return clip.copies.size() == 1; }));
    const Offering second({"--text", "two"});
    REQUIRE(eventually([&] { return clip.copies.size() == 2; }));
    clip.recording->setPaused(true);
    other.exec("ROLLBACK");
    CHECK(clip.saved());
    CHECK(clip.titles() == QStringList{"two", "one"});
}

TEST_CASE("Pause ends with the session")
{
    qputenv("XDG_SESSION_ID", "5");
    ClipRecording clip;
    clip.recording->setPaused(true);
    clip.stop();
    clip.start();
    CHECK(clip.recording->isPaused());
    Offering offer({"--text", "private"});
    QTest::qWait(300);
    CHECK(offer.requests().isEmpty());

    clip.stop();
    qputenv("XDG_SESSION_ID", "6");
    offer.close(); // with the old session
    clip.start();
    CHECK_FALSE(clip.recording->isPaused());
    const Offering next({"--text", "next"});
    CHECK(eventually([&] { return clip.titles() == QStringList{"next"}; }));
    qunsetenv("XDG_SESSION_ID");
}

TEST_CASE("Pause ends by itself")
{
    ClockedRecording clip;
    const app::Wording russian(app::Language::Russian), english(app::Language::English);
    clip.recording->pauseFor(std::chrono::minutes(5));
    CHECK(clip.left() == 5);
    CHECK(app::recordingText(*clip.recording, russian) == u"Запись приостановлена до 00:03"); // of the next day
    CHECK(app::recordingText(*clip.recording, english) == "Recording is paused until " + english.time(*clip.recording->pausedUntil()));
    auto offer = std::make_unique<Offering>(QStringList{"--text", "private"});
    clip.pass(5 * minute - 1);
    CHECK(clip.recording->isPaused());
    clip.pass(1);
    CHECK_FALSE(clip.recording->isPaused());
    CHECK_FALSE(clip.recording->pausedUntil());
    CHECK(app::recordingText(*clip.recording, russian) == u"Запись включена");
    QTest::qWait(300);
    CHECK(offer->requests().isEmpty());
    SECTION("the same recorder") {}
    SECTION("both run again")
    {
        clip.stop();
        clip.start();
        QTest::qWait(300);
        CHECK(offer->requests().isEmpty());
    }
    offer = std::make_unique<Offering>(QStringList{"--text", "next"});
    CHECK(eventually([&] { return clip.titles() == QStringList{"next"}; }));
}

TEST_CASE("Timed pause over clock changes and restarts")
{
    ClockedRecording clip;
    CHECK(app::Recording::Settings().pauseCheckMs <= 5'000);
    clip.recording->pauseFor(std::chrono::hours(1));
    SECTION("the clock is set, and Clip is killed")
    {
        int changes = 0;
        QObject::connect(clip.recording.get(), &app::Recording::changed, clip.recording.get(), [&] { ++changes; });
        clip.wall += 180 * minute;
        CHECK(eventually([&] { return changes > 0; })); // the end is another time of the day now
        CHECK(clip.left() == 60);
        clip.stop();
        clip.pass(20 * minute);
        clip.start();
        CHECK(clip.recording->isPaused());
        CHECK(clip.left() == 40);
        clip.pass(40 * minute - 1);
        CHECK(clip.recording->isPaused());
        clip.pass(1);
        CHECK_FALSE(clip.recording->isPaused());
    }
    SECTION("the computer sleeps")
    {
        clip.pass(120 * minute);
        CHECK_FALSE(clip.recording->isPaused());
    }
    SECTION("it ends while Clip is away")
    {
        auto offer = std::make_unique<Offering>(QStringList{"--text", "private"});
        QTest::qWait(300);
        clip.stop();
        clip.pass(60 * minute);
        clip.start();
        CHECK_FALSE(clip.recording->isPaused());
        CHECK_FALSE(QFile::exists(clip.endFile()));
        QTest::qWait(300);
        CHECK(offer->requests().isEmpty());
        offer = std::make_unique<Offering>(QStringList{"--text", "next"});
        CHECK(eventually([&] { return clip.titles() == QStringList{"next"}; }));
    }
    SECTION("it ends while Clip is quitting")
    {
        Offering offer({"--text", "private"});
        QTest::qWait(300);
        clip.recording->finish(3'000);
        clip.pass(60 * minute);
        CHECK(offer.requests().isEmpty());
        clip.stop();
        clip.start();
        CHECK_FALSE(clip.recording->isPaused());
        QTest::qWait(300);
        CHECK(offer.requests().isEmpty());
        CHECK(clip.titles().isEmpty());
    }
    SECTION("the user is earlier, and pauses again")
    {
        clip.recording->setPaused(false);
        CHECK_FALSE(QFile::exists(clip.endFile()));
        clip.recording->setPaused(true);
        clip.pass(60 * minute);
        CHECK(clip.recording->isPaused());
        CHECK(clip.left() == -1);
    }
}

TEST_CASE("End of the pause cannot be read")
{
    ClockedRecording clip;
    clip.recording->pauseFor(std::chrono::minutes(5));
    clip.stop();
    const QByteArray content = GENERATE("nothing", "", "\n", "soon\n", "5000000", "-1\n", "5000001 or so\n", "91400001\n");
    INFO(content.toStdString());
    REQUIRE(QFile::exists(clip.endFile()));
    REQUIRE(QFile::remove(clip.endFile()));
    if (content != "nothing") {
        QFile file(clip.endFile());
        REQUIRE(file.open(QIODevice::WriteOnly));
        file.write(content);
    }
    clip.start();
    CHECK(clip.recording->isPaused());
    CHECK(clip.left() == -1);
    clip.pass(2 * 24 * 60 * minute);
    CHECK(clip.recording->isPaused());
    clip.recording->setPaused(false);
    CHECK_FALSE(clip.recording->isPaused());
}

TEST_CASE("Pause is changed")
{
    ClockedRecording clip;
    clip.recording->pauseFor(std::chrono::minutes(5));
    clip.recording->pauseFor(std::chrono::hours(1));
    CHECK(clip.left() == 60);
    clip.pass(5 * minute);
    CHECK(clip.recording->isPaused());
    CHECK(clip.left() == 55);
    clip.recording->pauseFor({});
    CHECK(clip.left() == -1);
    CHECK(app::recordingText(*clip.recording, app::Wording(app::Language::Russian)) == u"Запись приостановлена");
    clip.pass(60 * minute);
    CHECK(clip.recording->isPaused());
    clip.stop();
    clip.start();
    CHECK(clip.recording->isPaused());
    CHECK(clip.left() == -1);
    clip.recording->pauseFor(std::chrono::minutes(5)); // and the other way
    CHECK(clip.left() == 5);
    clip.pass(5 * minute);
    CHECK_FALSE(clip.recording->isPaused());
}

TEST_CASE("Recorder of another version is replaced")
{
    ClipRecording clip(ClipRecording::Later);
    clip.settings.adoptMs = 5'000;
    clip.create();
    // The test in the part of the recorder that an update has left running.
    auto* socket = new QLocalSocket;
    socket->connectToServer(socketPath());
    REQUIRE(socket->waitForConnected());
    auto old = std::make_unique<Connection>(socket);
    int finish = 0, settled = 0;
    QObject::connect(old.get(), &Connection::received, old.get(), [&](const Message& message) {
        finish += std::holds_alternative<Finish>(message);
        settled += std::holds_alternative<Settled>(message);
        if (std::holds_alternative<Finish>(message))
            old->send(Copy{1, false, textCopy("from before the update")});
        if (std::holds_alternative<Settled>(message)) {
            old->send(Goodbye{});
            old->close();
        }
    });
    old->send(Hello{protocolVersion - 1, 4'000'000});
    clip.service->open(clip.service.get(), {});
    CHECK(eventually([&] { return finish == 1 && settled == 1; }));
    CHECK(eventually([&] { return clip.isReady; }, 4'000)); // its own one
    CHECK(clip.titles() == QStringList{"from before the update"});
}

TEST_CASE("Older recorder hands over its copies")
{
    ClipRecording clip(ClipRecording::Later);
    clip.settings.adoptMs = 5'000;
    clip.create();
    // One from before the rules. It ends the connection at every message that it does not know.
    QLocalSocket old;
    old.connectToServer(socketPath());
    REQUIRE(old.waitForConnected());
    old.write(frameOf(Hello{2, 4'000'000}));
    const QByteArray welcome = QByteArray::fromHex("0000000e" "01") + frameOf(Hello{protocolVersion, 0}).mid(5, 4)
        + QByteArray::fromHex("00" "ffffffff" "00" "00" "00" "00"); // not paused, no fingerprint, no tries, nothing kept out
    const QByteArray finish = frameOf(Finish{5'000});
    QByteArray said;
    REQUIRE(eventually([&] { return (said += old.readAll()).size() >= welcome.size() + finish.size(); }));
    CHECK(said.toHex() == (welcome + finish).toHex());
    old.write(frameOf(Copy{1, false, textCopy("one")}) + frameOf(Copy{2, false, textCopy("two")}));
    clip.service->open(clip.service.get(), {});
    CHECK(eventually([&] { return (said += old.readAll()).endsWith(frameOf(Settled{1}) + frameOf(Settled{2})); }));
    old.write(frameOf(Goodbye{}));
    old.disconnectFromServer();
    CHECK(eventually([&] { return clip.isReady; }, 4'000)); // its own one
    CHECK(clip.titles() == QStringList{"two", "one"});
    const Offering next({"--text", "next"});
    CHECK(eventually([&] { return clip.titles().value(0) == "next"; }));
}

TEST_CASE("Copies that wait are cleared too")
{
    ClipRecording clip;
    const QTemporaryDir folder;
    app::Settings settings(folder.path() + "/clip.conf");
    app::Retention retention(*clip.service, clip.recording.get(), settings);
    Database other(clip.file.path(), SQLITE_OPEN_READWRITE);
    other.exec("BEGIN IMMEDIATE");
    const Offering first({"--text", "one"});
    REQUIRE(eventually([&] { return clip.copies.size() == 1; }));
    const Offering second({"--text", "two"});
    REQUIRE(eventually([&] { return clip.copies.size() == 2; }));
    HistoryStore::Range lastHour;
    lastHour.fromMs = QDateTime::currentMSecsSinceEpoch() - 3'600'000;
    retention.clear(lastHour);
    other.exec("ROLLBACK");
    REQUIRE(clip.saved());
    QTest::qWait(500);
    CHECK(clip.titles().isEmpty());
    const Offering next({"--text", "afterwards"});
    CHECK(eventually([&] { return clip.titles() == QStringList{"afterwards"}; }));
    CHECK(clip.recording->report() == app::Recording::Report());
}

TEST_CASE("Cleared content does not come back")
{
    ClipRecording clip;
    const QTemporaryDir folder;
    app::Settings settings(folder.path() + "/clip.conf");
    auto offer = std::make_unique<Offering>(QStringList{"--text", "private"});
    clip.wait(1);
    REQUIRE(clip.titles() == QStringList{"private"});
    {
        app::Retention retention(*clip.service, clip.recording.get(), settings);
        HistoryStore::Range lastHour;
        lastHour.fromMs = QDateTime::currentMSecsSinceEpoch() - 3'600'000;
        SECTION("the last hour") { retention.clear(lastHour); }
        SECTION("everything") { retention.deleteAll(); }
        REQUIRE(eventually([&] { return clip.titles().isEmpty(); }));
    }
    clip.stop();
    clip.start();
    QTest::qWait(300);
    CHECK(clip.titles().isEmpty());
    offer = std::make_unique<Offering>(QStringList{"--text", "next"});
    CHECK(eventually([&] { return clip.titles() == QStringList{"next"}; }));
}
