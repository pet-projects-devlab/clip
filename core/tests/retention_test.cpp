#include "history_fixture.hpp"

#include <QRandomGenerator>

#include <catch2/generators/catch_generators.hpp>

#include <stop_token>
#include <thread>

#include <sys/resource.h>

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

QByteArray noise(qsizetype size, quint32 seed)
{
    QByteArray bytes(size, Qt::Uninitialized);
    QRandomGenerator random(seed);
    random.generate(bytes.begin(), bytes.end());
    return bytes;
}

qint64 bytesOnDisk(const HistoryFile& file)
{
    qint64 size = 0;
    for (const QString& name : file.names())
        size += name.endsWith("-shm") ? 0 : QFileInfo(file.folder() + '/' + name).size();
    return size;
}

// Texts that begin with "mark<number>x", and "keep<number>x" for each tenth.
QList<qint64> addMarked(HistoryStore& store, int count)
{
    StoreAccess::database(store).exec("PRAGMA synchronous = OFF");
    QRandomGenerator random(1);
    QList<qint64> marked;
    for (int i = 0; i < count; ++i) {
        QString text = (i % 10 == 0 ? QStringLiteral("keep%1x ") : QStringLiteral("mark%1x ")).arg(i);
        while (text.size() < 300)
            text += QString::number(random.generate64(), 36) + u' ';
        const qint64 id = valueOf(store.add(textCopy(text, now)));
        if (i % 10 != 0)
            marked << id;
    }
    StoreAccess::database(store).exec("PRAGMA synchronous = FULL");
    return marked;
}

QList<HistoryStore::EntryAt> entriesAt(HistoryStore& store, const QList<qint64>& ids)
{
    QList<HistoryStore::EntryAt> result;
    for (const qint64 id : ids)
        result << HistoryStore::EntryAt{id, valueOf(store.entry(id)).summary.position};
    return result;
}

// Every entry that stays is there and can be found, nothing else is, and the search index is sound.
void checkKept(HistoryStore& store, int count)
{
    Query query;
    query.words = "keep";
    CHECK(valueOf(store.count(query)) == count);
    CHECK(valueOf(store.count({})) == count);
    query.words = "mark";
    CHECK(valueOf(store.count(query)) == 0);
    CHECK_NOTHROW(StoreAccess::database(store).exec("INSERT INTO entry_search(entry_search, rank) VALUES ('integrity-check', 1)"));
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

TEST_CASE("Many deleted entries at the opening")
{
    const HistoryFile file;
    auto store = file.open();
    QByteArrayList marks;
    QList<qint64> ids;
    QRandomGenerator random(7);
    StoreAccess::database(*store).exec("PRAGMA synchronous = OFF");
    for (int i = 0; i < 2'000; ++i) {
        marks << "mark" + QByteArray::number(random.generate64(), 36);
        ids << valueOf(store->add(textCopy(QString::fromLatin1(marks.last()) + QStringLiteral(" words").repeated(i % 20))));
    }
    REQUIRE(store->add(textCopy("останется")));
    const qint64 deletion = valueOf(store->remove(ids));

    store.reset();
    store = file.open();

    CHECK(listed(*store).size() == 1);
    CHECK(valueOf(store->count({})) == 1);
    Query query;
    query.words = "mark";
    CHECK(valueOf(store->count(query)) == 0);
    CHECK(valueOf(store->restore(deletion)) == 0);
    CHECK(valueOf(store->waiting()).entries == 2'000);

    CHECK(eraseAll(*store) >= 10);
    CHECK(valueOf(store->waiting()).entries == 0);
    REQUIRE(valueOf(store->isRewriteDue())); // SQLite can leave rare stale copies, which only that takes away
    REQUIRE(store->rewrite());
    const QByteArray bytes = file.allBytes();
    QByteArrayList left;
    for (const QByteArray& mark : marks) {
        if (bytes.contains(mark))
            left << mark;
    }
    CHECK(left == QByteArrayList());
    CHECK(listed(*store).size() == 1);
}

TEST_CASE("Size limit shrinks the history")
{
    constexpr qint64 limit = 50'000'000;
    const HistoryFile file;
    const auto store = file.open();
    StoreAccess::database(*store).exec("PRAGMA synchronous = OFF");
    QRandomGenerator random(3);
    qint64 pinned = 0;
    for (quint32 i = 0; i < 330; ++i) {
        if (i % 3 == 0) {
            const qint64 id = valueOf(store->add(pictureCopy(noise(500'000, i), now + i)));
            if (i == 0)
                pinned = id;
        } else {
            QString text;
            while (text.size() < 2'000)
                text += QString::number(random.generate64(), 36) + u' ';
            REQUIRE(store->add(textCopy(text, now + i)));
        }
    }
    REQUIRE(store->setPinned(pinned, true));
    REQUIRE(store->add(textCopy("last", now + 2'000)));
    REQUIRE(bytesOnDisk(file) > 55'000'000);

    for (int check = 0; check < 5; ++check) {
        if (apply(*store, {.bytes = limit}, now + 3'000) == 0)
            break;
        eraseAll(*store);
    }

    CHECK(bytesOnDisk(file) <= limit);
    CHECK(bytesOnDisk(file) >= limit * 8 / 10);
    const QList<EntrySummary> left = listed(*store);
    CHECK(left.first().title == "last");
    CHECK(left.last().id == pinned);
    CHECK(left[left.size() - 2].lastCopiedMs == now + 330 - (left.size() - 2)); // only the oldest went
}

TEST_CASE("Erasing in pieces can be stopped")
{
    const HistoryFile file;
    const auto store = file.open();
    const QList<qint64> marked = addMarked(*store, 600);
    REQUIRE(valueOf(store->hide(entriesAt(*store, marked), HistoryStore::Reason::Limit)) == marked.size());
    const bool isWhole = GENERATE(false, true);
    int stopped = 0;
    for (int moment = 0; moment < 40; ++moment) {
        std::stop_source stop;
        std::jthread window([&] {
            ::usleep(static_cast<useconds_t>(moment * (isWhole ? 1'500 : 400)));
            stop.request_stop();
        });
        const qint64 before = valueOf(store->waiting()).entries;
        const auto result = isWhole ? store->eraseTexts(stop.get_token()) : [&]() -> Result<void> {
            const auto left = store->eraseSome(40, stop.get_token());
            return left ? Result<void>() : left.error();
        }();
        if (!result) {
            REQUIRE(result.error() == StoreError::Interrupted);
            CHECK(valueOf(store->waiting()).entries == before);
            ++stopped;
        }
        checkKept(*store, 60);
        REQUIRE(store->add(textCopy("keep0x", now)));
        REQUIRE(store->erase(valueOf(store->remove({listed(*store).first().id}))));
    }
    CHECK(stopped > 0);
    eraseAll(*store);
    checkKept(*store, 60);
    CHECK_FALSE(file.allBytes().contains("mark1x"));
}

TEST_CASE("Killed while erasing in pieces")
{
    const HistoryFile file;
    {
        const auto store = file.open();
        const QList<qint64> marked = addMarked(*store, 600);
        REQUIRE(store->hide(entriesAt(*store, marked), HistoryStore::Reason::Clearing));
    }
    for (int moment = 0; moment < 24; ++moment) {
        const pid_t child = ::fork();
        REQUIRE(child >= 0);
        if (child == 0) {
            const auto store = file.open();
            for (;;) {
                if (moment % 2 == 0)
                    (void)store->eraseTexts();
                (void)store->eraseSome(5);
            }
        }
        ::usleep(static_cast<useconds_t>(8'000 + moment * 3'000));
        REQUIRE(::kill(child, SIGKILL) == 0);
        REQUIRE(::waitpid(child, nullptr, 0) == child);
        checkKept(*file.open(), 60);
    }
    const auto store = file.open();
    eraseAll(*store);
    checkKept(*store, 60);
    REQUIRE(store->rewrite());
    CHECK_FALSE(file.allBytes().contains("mark"));
}

TEST_CASE("Cleared entries come before older ones that wait")
{
    const HistoryFile file;
    auto store = file.open();
    const QList<qint64> marked = addMarked(*store, 60);
    REQUIRE(store->hide(entriesAt(*store, marked.last(20)), HistoryStore::Reason::Limit));
    REQUIRE(store->hide(entriesAt(*store, marked.first(20)), HistoryStore::Reason::Clearing));
    if (GENERATE(false, true)) { // the order also holds after a restart
        store.reset();
        store = file.open();
    }
    const HistoryStore::Waiting left = valueOf(store->eraseSome(15));
    CHECK(left.entries == 25);
    CHECK(left.cleared == 5);
    CHECK(valueOf(store->eraseSome(5)).cleared == 0);
    // Then the newest.
    CHECK(valueOf(store->eraseSome(1)).entries == 19);
    Database& db = StoreAccess::database(*store);
    CHECK(db.number("SELECT count(*) FROM entry WHERE id = ?", marked.last()) == 0);
    CHECK(db.number("SELECT count(*) FROM entry WHERE id = ?", marked[marked.size() - 20]) == 1);
}

TEST_CASE("Large entries are erased one by one")
{
    const HistoryFile file;
    const auto store = file.open();
    REQUIRE(store->add(textCopy("small", now)));
    REQUIRE(store->add(pictureCopy(noise(50'000'000, 1), now)));
    REQUIRE(store->add(textCopy(QStringLiteral("слово ").repeated(200'000), now)));
    REQUIRE(valueOf(store->hide(valueOf(store->inRange({})), HistoryStore::Reason::Clearing)) == 3);

    CHECK(valueOf(store->eraseSome(200)).entries == 2);
    const HistoryStore::Waiting left = valueOf(store->eraseSome(200));
    CHECK(left.entries == 1);
    CHECK(left.isCleanUpLeft); // the space is given back in several steps
    CHECK(eraseAll(*store) >= 5);
    CHECK(bytesOnDisk(file) < 2'000'000);
}

TEST_CASE("Entries that cannot be erased go on waiting")
{
    const HistoryFile file;
    const auto store = file.open();
    REQUIRE(store->add(textCopy("останется", now)));
    const qint64 id = valueOf(store->add(pictureCopy(noise(300'000, 1), now)));
    const qint64 deletion = valueOf(store->remove({id}));

    // No file may grow beyond a limit, as if the disk were full.
    rlimit limit{};
    REQUIRE(::getrlimit(RLIMIT_FSIZE, &limit) == 0);
    const rlimit low{1'000, limit.rlim_max};
    ::signal(SIGXFSZ, SIG_IGN);
    REQUIRE(::setrlimit(RLIMIT_FSIZE, &low) == 0);
    const auto failed = store->erase(deletion);
    REQUIRE(::setrlimit(RLIMIT_FSIZE, &limit) == 0);

    CHECK_FALSE(failed);
    CHECK(valueOf(store->waiting()).entries == 1);
    CHECK(valueOf(store->restore(deletion)) == 0);
    eraseAll(*store);
    CHECK(listed(*store).size() == 1);
    CHECK(StoreAccess::database(*store).number("SELECT count(*) FROM entry") == 1);
}

TEST_CASE("Copy does not write back a large log")
{
    const HistoryFile file;
    const auto store = file.open();
    const QList<qint64> marked = addMarked(*store, 600);
    REQUIRE(store->hide(entriesAt(*store, marked), HistoryStore::Reason::Limit));
    CHECK(valueOf(store->waiting()).isMuch);
    // A log that is large already, as after indexing a large history anew.
    REQUIRE(store->add(pictureCopy(noise(20'000'000, 1), now)));
    REQUIRE(store->eraseTexts()); // leaves writing it back to the next piece
    const qint64 log = QFileInfo(file.path() + "-wal").size();
    REQUIRE(log > 16'000'000);

    REQUIRE(store->add(textCopy("keep600x", now)));

    CHECK(QFileInfo(file.path() + "-wal").size() >= log);
    CHECK_FALSE(valueOf(store->waiting()).isMuch);
    eraseAll(*store);
    CHECK(QFileInfo(file.path() + "-wal").size() == 0);
}

TEST_CASE("Entries of chosen programs")
{
    const HistoryFile file;
    const auto store = file.open();
    const auto add = [&](const QString& text, const std::optional<Program>& program) {
        NewEntry copy = textCopy(text, 100);
        copy.program = program;
        return valueOf(store->add(copy));
    };
    const Program one{"org.example.One", "One"}, oneToo{"one", "One"}, other{"it's, \"other\"", "Other"};
    add("first", one);
    add("second", oneToo);
    add("third", other);
    add("unknown", std::nullopt);
    REQUIRE(store->setPinned(add("pinned", one), true));
    REQUIRE(store->remove({add("deleted", one)}));
    REQUIRE(store->hide(entriesAt(*store, {add("hidden", one)}), HistoryStore::Reason::Limit));

    const auto chosen = [&](const HistoryStore::Range& range) {
        QStringList titles;
        for (const HistoryStore::EntryAt& entry : valueOf(store->inRange(range)))
            titles << valueOf(store->entry(entry.id)).summary.title;
        return titles;
    };
    CHECK(chosen({}) == QStringList{"first", "second", "third", "unknown"}); // no program given: all
    CHECK(chosen({.programIds = {"org.example.One"}}) == QStringList{"first"});
    CHECK(chosen({.programIds = {"org.example.One", "one", "absent"}}) == QStringList{"first", "second"});
    CHECK(chosen({.programIds = {other.id}}) == QStringList{"third"});
    CHECK(chosen({.programIds = {"absent"}}).isEmpty());
    CHECK(chosen({.programIds = {""}}).isEmpty());
    CHECK(chosen({.fromMs = 101, .programIds = {"one"}}).isEmpty()); // both count
}

TEST_CASE("Counts by program")
{
    const HistoryFile file;
    const auto store = file.open();
    CHECK(valueOf(store->programCounts()).isEmpty());
    const auto add = [&](const QString& text, const QString& id) {
        NewEntry copy = textCopy(text);
        if (!id.isEmpty())
            copy.program = Program{id, "Name of " + id};
        return valueOf(store->add(copy));
    };
    REQUIRE(store->setPinned(add("1", "a"), true));
    add("2", "a");
    add("3", "a");
    REQUIRE(store->setPinned(add("4", "only pinned"), true));
    REQUIRE(store->remove({add("5", "only deleted")}));
    REQUIRE(store->remove({add("6", "a")}));
    REQUIRE(store->hide(entriesAt(*store, {add("7", "a")}), HistoryStore::Reason::Clearing));
    add("8", "");
    add("9", "newest");

    QStringList found;
    for (const HistoryStore::ProgramCount& count : valueOf(store->programCounts()))
        found << QStringLiteral("%1, %2: %3 and %4").arg(count.program.id, count.program.name).arg(count.entries).arg(count.pinned);
    // The most recently used first, as in programs().
    CHECK(found == QStringList{"newest, Name of newest: 1 and 0", "only pinned, Name of only pinned: 0 and 1", "a, Name of a: 2 and 1"});
}
