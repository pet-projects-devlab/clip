#include "format_names.hpp"
#include "played_clip.hpp"
#include "reader_fixture.hpp"

#include <catch2/generators/catch_generators.hpp>

using namespace clip;
using namespace clip::handover;
using namespace clip::recorder;
using namespace clip::test;

TEST_CASE("Recorder without rules reads nothing")
{
    SECTION("two copies before the rules")
    {
        PlayedClip clip({}, PlayedClip::WithoutRules);
        Offering first({"--text", "first"});
        QTest::qWait(300);
        Offering second({"--text", "second"});
        QTest::qWait(2'000);
        CHECK(first.requests().isEmpty());
        CHECK(second.requests().isEmpty());
        clip.giveRules();
        CHECK(clip.has("second"));
        CHECK(first.requests().isEmpty());
        CHECK(eventually([&] { return clip.problems == std::map<ProblemKind, int>{{ProblemKind::TooEarly, 1}}; }));
        const Offering third({"--text", "third"});
        CHECK(clip.has("third"));
        CHECK(clip.texts() == QStringList{"second", "third"});
        CHECK(clip.problems.size() == 1);
    }
    SECTION("the program has closed before the rules come")
    {
        MadeReading reading(MadeReading::Later);
        reading.clipboard.copy({{"text/plain", "text"}});
        reading.clipboard.empty();
        CHECK(reading.problems.isEmpty());
        reading.reader.setRules({});
        reading.reader.begin({});
        CHECK(reading.problems == QList<ProblemKind>{ProblemKind::TooEarly});
        CHECK(reading.clipboard.requests.isEmpty());
        CHECK(reading.entries.isEmpty());
    }
    SECTION("an older clip gives none")
    {
        PlayedClip clip({}, PlayedClip::WithoutRules);
        Offering offer({"--text", "text"});
        clip.connection->send(Welcome{});
        QTest::qWait(1'000);
        CHECK(offer.requests().isEmpty());
        clip.connection->send(Finish{1'000});
        CHECK(eventually([&] { return clip.goodbyes == 1; }));
        CHECK(clip.copies.isEmpty());
        CHECK(clip.problems.empty()); // it could not read that message
    }
}

TEST_CASE("Changes before the rules")
{
    using Content = QList<MadeClipboard::Answer>;
    const Content one{{"text/plain", "one"}}, two{{"text/plain", "two"}}, own{{ownMark, "1"}, {"text/plain", "own"}},
        refill{{refillMark, ""}, {"text/plain", "refill"}}, selected{{selectionMark, ""}, {"text/plain", "selected"}};
    struct Case {
        const char* name;
        std::function<void(MadeReading&)> happens;
        Welcome known;
        int reported;
        QStringList recorded;
    };
    const auto [name, happens, known, reported, recorded] = GENERATE_COPY(values<Case>({
        {"nothing", [](MadeReading&) {}, {}, 0, {}},
        {"one copy", [=](MadeReading& r) { r.clipboard.copy(one); }, {}, 0, {"one"}},
        {"one change for three copies", [=](MadeReading& r) { r.clipboard.copy(one, {.changes = 3}); }, {}, 2, {"one"}},
        {"a closed program, then a copy", [=](MadeReading& r) { r.clipboard.copy(one), r.clipboard.empty(), r.clipboard.copy(two); }, {}, 1, {"two"}},
        {"told anew by the desktop", [=](MadeReading& r) { r.clipboard.copy(one, {.present = true}); }, {}, 0, {"one"}},
        {"a refill", [=](MadeReading& r) { r.clipboard.copy(refill); }, {}, 0, {}},
        {"a refill told by the source", [=](MadeReading& r) { r.clipboard.copy(one, {.refill = true}); }, {}, 0, {}},
        {"a copy, then its refill", [=](MadeReading& r) { r.clipboard.copy(one), r.clipboard.empty(), r.clipboard.copy(refill); }, {}, 1, {}},
        {"Clip's own", [=](MadeReading& r) { r.clipboard.copy(own); }, {}, 0, {}},
        {"a copy, then Clip's own", [=](MadeReading& r) { r.clipboard.copy(one), r.clipboard.copy(own); }, {}, 1, {}},
        {"a selection copied by Klipper", [=](MadeReading& r) { r.clipboard.copy(selected); }, {}, 0, {}},
        {"in a pause", [=](MadeReading& r) { r.clipboard.copy(one), r.clipboard.copy(two); }, {.paused = true}, 0, {}},
        {"at a login", [=](MadeReading& r) { r.clipboard.copy(one), r.clipboard.copy(two); }, {.isLogin = true}, 0, {}},
        {"kept out before", [=](MadeReading& r) { r.clipboard.copy(one); }, {.keptOut = true}, 0, {}},
    }));
    INFO(name);
    MadeReading reading(MadeReading::Later);
    happens(reading);
    CHECK(reading.clipboard.requests.isEmpty());
    CHECK(reading.present() == 0);
    CHECK(reading.problems.isEmpty());
    reading.reader.setRules({});
    reading.reader.begin(known);
    CHECK(reading.problems == QList<ProblemKind>(reported, ProblemKind::TooEarly));
    QStringList texts;
    for (const NewEntry& entry : std::as_const(reading.entries))
        texts << QString::fromUtf8(entry.formats.value(0).data);
    CHECK(texts == recorded);
    if (recorded.isEmpty())
        CHECK(reading.clipboard.requests.isEmpty());
    else
        CHECK(reading.onlyIfNew == QList<bool>{true}); // clip may have it from an earlier recorder
    CHECK(reading.present() == (recorded.isEmpty() ? 0 : 1));

    // What came then has no effect any more.
    if (known.paused)
        reading.reader.setPaused(false);
    reading.clipboard.copy({{"text/plain", "next"}});
    CHECK(reading.newest().summary.title == "next");
    CHECK(reading.problems.size() == reported);
}

TEST_CASE("Program of a copy from before the rules")
{
    const Program editor{"editor", "Editor"};
    MadeReading reading(MadeReading::Later);
    Change change;
    change.findProgram = [&](FirstReport) { return FoundProgram{editor, {editor.id}}; };
    reading.clipboard.copy({{"text/plain", "text"}}, change);
    const qint64 copiedAt = QDateTime::currentMSecsSinceEpoch();
    QTest::qWait(300);
    reading.reader.setRules({});
    reading.reader.begin({});
    REQUIRE(reading.entries.size() == 1);
    CHECK(reading.entries.first().program == editor);
    CHECK(reading.entries.first().copiedAtMs <= copiedAt);
}

TEST_CASE("Rules stay while Clip is gone")
{
    PlayedClip clip;
    clip.goAway();
    const Offering offer({"--text", "ordinary"});
    QTest::qWait(500);
    clip.listen();
    CHECK(clip.has("ordinary"));
    CHECK(clip.problems.empty());
    CHECK(clip.starts() == 1);
}
