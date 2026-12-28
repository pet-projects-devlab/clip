#include "history_fixture.hpp"

#include <catch2/generators/catch_generators.hpp>

using namespace clip;
using namespace clip::test;

namespace {

constexpr qint64 hour = 3'600'000;
constexpr qint64 day = 24 * hour;
constexpr qint64 now = 20'000 * day;

NewEntry pictureCopy(const QByteArray& data, qint64 copiedAtMs)
{
    NewEntry copy;
    copy.formats = {{"image/png", data}};
    copy.copiedAtMs = copiedAtMs;
    return copy;
}

NewEntry pictureFileCopy(qint64 copiedAtMs)
{
    NewEntry copy;
    copy.files = {FileDetails{"file:///home/u/picture.png", false, 1'000, 1}};
    copy.copiedAtMs = copiedAtMs;
    return copy;
}

QStringList titles(HistoryStore& store)
{
    QStringList result;
    for (const EntrySummary& entry : listed(store))
        result << entry.title;
    return result;
}

// Hides what the rules say, and returns how many entries went.
int apply(HistoryStore& store, const KeepRules& rules, qint64 nowMs = now)
{
    return valueOf(store.hide(valueOf(store.outdated(rules, nowMs)), HistoryStore::Reason::Limit));
}

} // namespace

TEST_CASE("Entries past their age go")
{
    const HistoryFile file;
    const auto store = file.open();
    REQUIRE(store->add(textCopy("copied again", now - 60 * day)));
    REQUIRE(store->setPinned(valueOf(store->add(textCopy("pinned", now - 31 * day))), true));
    REQUIRE(store->add(textCopy("old", now - 31 * day)));
    REQUIRE(store->add(textCopy("young", now - 29 * day)));
    REQUIRE(store->add(textCopy("copied again", now - 2 * day)));

    CHECK(apply(*store, {.days = 30}) == 1);

    CHECK(titles(*store) == QStringList{"copied again", "young", "pinned"});
    CHECK(valueOf(store->count({})) == 3);
    CHECK(valueOf(store->waiting()).entries == 1);
    CHECK(valueOf(store->outdated({.days = 30}, now)).isEmpty());
}

TEST_CASE("Pictures have their own age")
{
    const HistoryFile file;
    const auto store = file.open();
    REQUIRE(store->add(textCopy("text", now - 8 * day)));
    const qint64 picture = valueOf(store->add(pictureCopy("picture", now - 8 * day)));
    REQUIRE(store->add(pictureFileCopy(now - 8 * day)));
    REQUIRE(store->add(pictureCopy("young picture", now - 6 * day)));

    CHECK(apply(*store, {.pictureDays = 7}) == 1);

    CHECK(errorOf(store->entry(picture)) == StoreError::NotFound);
    CHECK(listed(*store).size() == 3);
}

TEST_CASE("Number limit keeps the newest")
{
    const HistoryFile file;
    const auto store = file.open();
    StoreAccess::database(*store).exec("PRAGMA synchronous = OFF");
    for (int i = 0; i < 1'200; ++i) {
        const qint64 id = valueOf(store->add(textCopy(QString::number(i), now - 1'200 + i)));
        if (i < 5)
            REQUIRE(store->setPinned(id, true));
    }

    CHECK(apply(*store, {.entries = 1'000}) == 195);

    const QList<EntrySummary> left = valueOf(store->page({}, 2'000));
    REQUIRE(left.size() == 1'005);
    CHECK(left[999].title == "200");
    CHECK(left[1'000].title == "4");
    CHECK(left[1'004].title == "0");
}

TEST_CASE("Entry with a wrong old date")
{
    const HistoryFile file;
    const auto store = file.open();
    REQUIRE(store->add(textCopy("yesterday", now - day)));
    REQUIRE(store->add(textCopy("of 1970", 1)));

    CHECK(apply(*store, {.days = 30}, now) == 0);
    CHECK(apply(*store, {.days = 30}, now + 28 * day) == 0);
    CHECK(apply(*store, {.days = 30}, now + 30 * day) == 2);
}

TEST_CASE("Entries dated in the future")
{
    const HistoryFile file;
    const auto store = file.open();
    REQUIRE(store->add(textCopy("future, old", now + 700 * day)));
    REQUIRE(store->add(textCopy("old", now - 40 * day)));
    REQUIRE(store->add(textCopy("future, young", now + 700 * day)));

    // Nothing shows how old the last one is, so it stays. The first one lies below nothing certain either.
    CHECK(apply(*store, {.days = 30}) == 1);
    CHECK(titles(*store) == QStringList{"future, young", "future, old"});

    REQUIRE(store->add(textCopy("today", now)));
    CHECK(apply(*store, {.days = 30}) == 2); // both lie below one that is surely young
    CHECK(titles(*store) == QStringList{"today"});
}

TEST_CASE("Several limits together")
{
    const HistoryFile file;
    const auto store = file.open();
    REQUIRE(store->add(textCopy("past its age", now - 50 * day)));
    REQUIRE(store->add(textCopy("one too many", now - 20 * day)));
    REQUIRE(store->add(pictureCopy("picture", now - 9 * day)));
    REQUIRE(store->add(textCopy("a", now - 3 * day)));
    REQUIRE(store->add(textCopy("b", now - 2 * day)));

    CHECK(apply(*store, {.days = 30, .pictureDays = 7, .entries = 3}) == 3);
    CHECK(titles(*store) == QStringList{"b", "a"});
    CHECK(valueOf(store->outdated({}, now)).isEmpty());
}

TEST_CASE("Chosen entries that changed meanwhile stay")
{
    const HistoryFile file;
    const auto store = file.open();
    const qint64 pinned = valueOf(store->add(textCopy("pinned", now - 40 * day)));
    REQUIRE(store->add(textCopy("copied again", now - 40 * day)));
    const qint64 undone = valueOf(store->add(textCopy("undone", now - 40 * day)));
    REQUIRE(store->add(textCopy("goes", now - 40 * day)));

    const qint64 deletion = valueOf(store->remove({undone}));
    const QList<HistoryStore::EntryAt> chosen = valueOf(store->outdated({.days = 30}, now));
    REQUIRE(chosen.size() == 3); // one that can still be brought back is not touched
    REQUIRE(store->setPinned(pinned, true));
    REQUIRE(store->add(textCopy("copied again", now)));

    CHECK(valueOf(store->hide(chosen, HistoryStore::Reason::Limit)) == 1);
    CHECK(titles(*store) == QStringList{"copied again", "pinned"});
    CHECK(valueOf(store->restore(deletion)) == 1);
    CHECK(titles(*store) == QStringList{"copied again", "undone", "pinned"});
}

TEST_CASE("Hidden for good")
{
    const HistoryFile file;
    auto store = file.open();
    const auto reason = GENERATE(HistoryStore::Reason::Limit, HistoryStore::Reason::Clearing);
    REQUIRE(store->add(textCopy("words", now - hour)));
    REQUIRE(valueOf(store->hide(valueOf(store->inRange({})), reason)) == 1);

    const HistoryStore::Waiting waiting = valueOf(store->waiting());
    CHECK(waiting.entries == 1);
    CHECK(waiting.cleared == (reason == HistoryStore::Reason::Clearing ? 1 : 0));
    CHECK(valueOf(store->restore(static_cast<qint64>(reason))) == 0);
    Query query;
    query.words = "words";
    CHECK(listed(*store, query).isEmpty());

    // A later deletion gets a number of its own and can be undone.
    const qint64 other = valueOf(store->add(textCopy("other", now)));
    CHECK(valueOf(store->restore(valueOf(store->remove({other})))) == 1);

    SECTION("copied again it is a new entry")
    {
        REQUIRE(store->add(textCopy("words", now)));
        CHECK(listed(*store, query).size() == 1);
        CHECK(listed(*store, query).first().firstCopiedMs == now);
        CHECK(valueOf(store->waiting()).entries == 0);
    }
    SECTION("also after a restart")
    {
        store.reset();
        store = file.open();
        CHECK(titles(*store) == QStringList{"other"});
        CHECK_FALSE(file.allBytes().contains("words"));
    }
}

TEST_CASE("Borders of a range")
{
    const HistoryFile file;
    const auto store = file.open();
    for (const qint64 time : {99, 100, 199, 200})
        REQUIRE(store->add(textCopy(QString::number(time), time)));
    REQUIRE(store->add(pictureCopy("picture", 150)));
    REQUIRE(store->setPinned(valueOf(store->add(textCopy("pinned", 150))), true));

    const auto number = [&](const HistoryStore::Range& range) { return valueOf(store->inRange(range)).size(); };
    CHECK(number({}) == 5);
    CHECK(number({.fromMs = 100, .toMs = 200}) == 3);
    CHECK(number({.fromMs = 100, .toMs = 200, .picturesOnly = true}) == 1);
    CHECK(number({.toMs = 100}) == 1);
    CHECK(number({.fromMs = 200}) == 1);
    CHECK(number({.fromMs = 201}) == 0);
}
