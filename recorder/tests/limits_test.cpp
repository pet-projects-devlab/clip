#include "played_clip.hpp"
#include "reader_fixture.hpp"
#include "waiting_copies.hpp"

#include <QElapsedTimer>
#include <QTimer>

using namespace clip;
using namespace clip::handover;
using namespace clip::recorder;
using namespace clip::test;

namespace {

const QByteArray text = "text/plain;charset=utf-8";
constexpr qint64 mb = 1024 * 1024;

} // namespace

TEST_CASE("Copies in quick succession")
{
    PlayedClip clip;
    const Offering offer({"--text", "text", "--rapid", "30", "100"});
    CHECK(clip.has("text 30", 10'000));
    QStringList expected;
    for (int i = 1; i <= 30; ++i)
        expected << "text " + QString::number(i);
    CHECK(clip.texts() == expected);
    CHECK(clip.problems.empty());
}

TEST_CASE("Program that copies in a loop")
{
    PlayedClip clip;
    Offering offer({"--text", "text", "--loop"});
    QTest::qWait(3'000);
    const auto requests = offer.requests().size();
    CHECK(requests > 10);
    CHECK(clip.copies.size() <= 25);
    CHECK(clip.problems == std::map<ProblemKind, int>{{ProblemKind::Loop, 1}});
    QTest::qWait(1'000);
    CHECK(offer.requests().size() == requests);
    const Offering next({"--text", "next"});
    CHECK(clip.has("next"));
}

TEST_CASE("Copy at the limit")
{
    PlayedClip clip;
    const Offering fits({"--png", "10x10", "--size", "63"});
    CHECK(eventually([&] { return clip.copies.size() == 1; }, 20'000));
    const Offering tooLarge({"--png", "10x10", "--size", "65"});
    CHECK(eventually([&] { return clip.problems.contains(ProblemKind::TooLarge); }, 20'000));
    const Offering next({"--text", "next"});
    CHECK(clip.has("next"));
    REQUIRE(clip.copies.size() == 2);
    CHECK(clip.copies[0].entry.formats.first().data.size() == 63 * mb);
    CHECK(clip.copies[0].entry.imageSize == QSize(10, 10));
    CHECK(clip.problems[ProblemKind::TooLarge] == 1);
}

TEST_CASE("Oversized formatting is left out")
{
    PlayedClip clip;
    const Offering offer({"--text", QString(1024, 'a'), "--html", "<b>", "--size", "70"});
    CHECK(eventually([&] { return !clip.copies.isEmpty(); }, 20'000));
    CHECK(names(clip.copies.value(0).entry.formats) == QByteArrayList{text});
    CHECK(eventually([&] { return clip.problems == std::map<ProblemKind, int>{{ProblemKind::FormattingLeftOut, 1}}; }));
}

TEST_CASE("Endless content")
{
    PlayedClip clip;
    QElapsedTimer clock;
    clock.start();
    {
        const Offering offer({"--text", "", "--endless"});
        CHECK(eventually([&] { return !clip.problems.empty(); }, 15'000));
        CHECK(clip.copies.isEmpty());
    }
    const Offering next({"--text", "next"});
    CHECK(clip.has("next", 15'000));
    CHECK(clip.copies.size() == 1);
}

TEST_CASE("Program that does not answer")
{
    PlayedClip clip;
    Offering offer({"--text", "text", "--html", "<b>", "--silent", text, "--silent", "text/html"});
    CHECK(eventually([&] { return clip.problems == std::map<ProblemKind, int>{{ProblemKind::NoAnswer, 1}}; }, 11'000));
    CHECK(offer.requests() == QByteArrayList{text});
    const Offering next({"--text", "next"});
    CHECK(clip.has("next"));
    CHECK(clip.copies.size() == 1);
    CHECK(clip.starts() == 1);
}

TEST_CASE("Formatting that does not arrive")
{
    PlayedClip clip;
    Offering offer({"--html", "<b>", "--rtf", "{", "--text", "text", "--silent", "text/html"});
    CHECK(clip.has("text", 11'000));
    CHECK(names(clip.copies.first().entry.formats) == QByteArrayList{text});
    CHECK(offer.requests() == QByteArrayList{text, "text/html"});
}

TEST_CASE("Program that delivers very slowly")
{
    // Shorter than 10 s and 3 s, because on X11 Qt gives up by itself after 5 s.
    PlayedClip clip("reading=4000,retry=1500");
    clip.holdsBack = true;
    const Offering waiting({"--text", "text", "--rapid", "5", "50"});
    REQUIRE(clip.has("text 5"));

    Offering offer({"--text", "slow", "--drip"});
    REQUIRE(eventually([&] { return offer.requests().size() == 1; }));
    QElapsedTimer clock;
    clock.start();
    CHECK(eventually([&] { return offer.requests().size() == 2; }, 15'000));
    CHECK(clock.restart() > 3'700);
    CHECK(eventually([&] { return clip.starts() == 3; }, 10'000));
    CHECK(clock.elapsed() > 1'200);
    CHECK(clock.elapsed() < 3'800);
    QTest::qWait(1'000);
    CHECK(offer.requests().size() == 2);
    const Offering next({"--text", "next"});
    CHECK(clip.has("next"));
    clip.settle();
    CHECK(clip.texts() == QStringList{"text 1", "text 2", "text 3", "text 4", "text 5", "next"});
    CHECK(clip.problems == std::map<ProblemKind, int>{{ProblemKind::NoAnswer, 1}}); // it was one copy

    const Offering another({"--text", "another", "--silent", text}); // the same formats, but not the same copy
    CHECK(eventually([&] { return clip.problems[ProblemKind::NoAnswer] == 2; }, 10'000));
}

TEST_CASE("Formatting without an end is one copy")
{
    PlayedClip clip("reading=1500,retry=800");
    const Offering offer({"--text", "text", "--html", "x", "--drip"});
    CHECK(eventually([&] { return clip.starts() == 3; }, 10'000));
    REQUIRE(clip.copies.size() == 2);
    CHECK_FALSE(clip.copies[0].onlyIfNew);
    CHECK(clip.copies[1].onlyIfNew); // the same once more, which must not change its time
}

TEST_CASE("Copy made while a program does not answer")
{
    PlayedClip clip("reading=3000");
    const Offering offer({"--text", "slow", "--drip"});
    QTest::qWait(500);
    const Offering second({"--text", "second"});
    CHECK(clip.has("second", 10'000));
    CHECK(clip.copies.size() == 1);
}

TEST_CASE("One report that stands for many changes")
{
    MadeReading reading;
    Change change;
    change.changes = 21;
    reading.clipboard.copy({{"text/plain", "a"}}, change);
    CHECK(reading.clipboard.requests.isEmpty()); // it waits until the changes stop
    CHECK(reading.problems == QList<ProblemKind>{ProblemKind::Loop});
    CHECK(eventually([&] { return reading.entries.size() == 1; }));
}

TEST_CASE("Waiting copies up to the limit")
{
    WaitingCopies copies;
    const auto copy = [](quint64 number, qint64 size) {
        Copy copy;
        copy.number = number;
        copy.entry.formats = {{"text/plain", QByteArray(size, 'x')}};
        return copy;
    };
    for (quint64 number = 1; number <= 5; ++number)
        CHECK(copies.add(copy(number, 50 * mb)) == 0);
    CHECK(copies.add(copy(6, 5 * mb)) == 0);
    CHECK(copies.add(copy(7, 60 * mb)) == 2); // the two oldest have to go
    CHECK(copies.all().front().number == 3);
    copies.settle(4);
    copies.settle(4);
    CHECK(copies.all().size() == 4);
    CHECK(copies.add(copy(8, 50 * mb)) == 0);
}
