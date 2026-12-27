#include "running_clip.hpp"

#include <QElapsedTimer>

using namespace clip;
using namespace clip::test;

TEST_CASE("Copies while Clip is gone")
{
    RunningClip clip;
    const qint64 before = QDateTime::currentMSecsSinceEpoch();
    killProcess(clip.clips().value(0));
    REQUIRE(eventually([&] { return clip.clips().isEmpty(); }));
    const Offering first({"--text", "one"}), second({"--text", "two"}), third({"--text", "three"});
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
