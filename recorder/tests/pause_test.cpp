#include "recording_fixture.hpp"
#include "retention.hpp"

using namespace clip;
using namespace clip::handover;
using namespace clip::test;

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
    const QByteArray welcome = QByteArray::fromHex("00000010" "01") + frameOf(Hello{protocolVersion, 0}).mid(5, 4)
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
