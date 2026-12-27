#include "history_fixture.hpp"

using namespace clip;
using namespace clip::test;

TEST_CASE("Repeated text moves to the top")
{
    const HistoryFile file;
    const auto store = file.open();
    NewEntry copy = textCopy("Порядок оплаты", 1'000);
    copy.program = Program{"org.kde.kate", "Kate"};
    const qint64 id = valueOf(store->add(copy));
    REQUIRE(store->setPinned(id, true));
    REQUIRE(store->add(textCopy("another", 2'000)));

    copy.copiedAtMs = 3'000;
    copy.program = Program{"firefox", "Firefox"};
    CHECK(valueOf(store->add(copy)) == id);

    const QList<EntrySummary> entries = listed(*store);
    REQUIRE(entries.size() == 2);
    CHECK(entries[0].id == id);
    CHECK(entries[0].pinned);
    CHECK(entries[0].firstCopiedMs == 1'000);
    CHECK(entries[0].lastCopiedMs == 3'000);
    CHECK(entries[0].program == copy.program);
}

TEST_CASE("Repeated copy without a known program")
{
    const HistoryFile file;
    const auto store = file.open();
    NewEntry copy = textCopy("Порядок оплаты", 1'000);
    const std::optional<Program> kate = Program{"org.kde.kate", "Kate"};
    copy.program = kate;
    const qint64 id = valueOf(store->add(copy));
    copy.program.reset();
    CHECK(valueOf(store->add(copy)) == id);
    CHECK(listed(*store).first().program == kate);

    // One that was deleted comes back as a new one.
    REQUIRE(store->remove({id}));
    CHECK(valueOf(store->add(copy)) == id);
    CHECK_FALSE(listed(*store).first().program);
    copy.program = kate;
    REQUIRE(store->add(copy));
    CHECK(listed(*store).first().program == kate);
}

TEST_CASE("Newest formatting wins")
{
    const HistoryFile file;
    const auto store = file.open();
    REQUIRE(store->add(formattedCopy("words", "<b>words</b> long")));
    const NewEntry second = formattedCopy("words", "<i>words</i>");
    const qint64 id = valueOf(store->add(second));

    REQUIRE(listed(*store).size() == 1);
    const Entry entry = valueOf(store->entry(id));
    CHECK(entry.formats == second.formats);
    CHECK(entry.summary.size == 5 + 12);
}

TEST_CASE("Plain and formatted copies stay apart")
{
    const HistoryFile file;
    const auto store = file.open();
    REQUIRE(store->add(formattedCopy("words", "<b>words</b>")));
    REQUIRE(store->add(textCopy("words")));

    const QList<EntrySummary> entries = listed(*store);
    REQUIRE(entries.size() == 2);
    CHECK_FALSE(entries[0].formatted);
    CHECK(entries[1].formatted);
}

TEST_CASE("Repeated pictures and file lists")
{
    const HistoryFile file;
    const auto store = file.open();
    NewEntry picture;
    picture.formats = {{"image/png", "picture"}};
    REQUIRE(store->add(picture));
    REQUIRE(store->add(picture));

    const FileDetails a{"file:///a", false, 10, 1}, b{"file:///b", false, 20, 1};
    const FileDetails aGrown{"file:///a", false, 15, 2};
    NewEntry list, listAgain, otherOrder;
    list.files = {a, b};
    listAgain.files = {aGrown, b};
    otherOrder.files = {b, a};
    REQUIRE(store->add(list));
    const qint64 id = valueOf(store->add(listAgain));
    REQUIRE(store->add(otherOrder));

    const QList<EntrySummary> entries = listed(*store);
    REQUIRE(entries.size() == 3);
    CHECK(entries[0].type == EntryType::Files);
    CHECK(entries[1].id == id);
    CHECK(entries[1].filesSize == 35);
    CHECK(entries[2].type == EntryType::Image);
    CHECK(valueOf(store->entry(id)).files == listAgain.files);
}
