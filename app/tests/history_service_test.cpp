#include "service_fixture.hpp"

#include <QFileInfo>

#include <sys/stat.h>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

ino_t inodeOf(const QString& path)
{
    struct stat info {};
    REQUIRE(::stat(QFile::encodeName(path).constData(), &info) == 0);
    return info.st_ino;
}

Query wordsQuery(const QString& words)
{
    Query query;
    query.words = words;
    return query;
}

} // namespace

TEST_CASE("Newest input wins")
{
    const HistoryFile file;
    prepare(file, [](HistoryStore& store) {
        for (const char* text : {"а", "аб", "б"})
            REQUIRE(store.add(textCopy(QString::fromUtf8(text))));
    });
    HistoryService service(file.path());
    openService(service);
    QObject context;
    QStringList arrived;
    const auto ask = [&](const QString& words) {
        service.list(wordsQuery(words), {}, &context, [&, words](const Result<ListPage>& page) {
            arrived << words + ": " + titles(valueOf(page).others).join(',');
        });
        service.count(wordsQuery(words), &context, [&, words](const Result<Counts>& counts) {
            arrived << words + ": " + QString::number(valueOf(counts).found) + '/' + QString::number(valueOf(counts).total);
        });
    };

    SECTION("while the first is waiting")
    {
        Occupied busy(service);
        ask("а");
        ask("аб");
        busy.release();
        REQUIRE(eventually([&] { return arrived.size() >= 2; }));
    }
    SECTION("while the result of the first has not been taken yet")
    {
        ask("а");
        std::binary_semaphore done(0);
        service.occupy([&](HistoryStore*) { done.release(); });
        done.acquire(); // both results are ready, but no event has been handled
        ask("аб");
        REQUIRE(eventually([&] { return arrived.size() >= 2; }));
    }
    QTest::qWait(100);
    CHECK(arrived == QStringList{"аб: аб", "аб: 1/3"});
}

TEST_CASE("Two that ask do not cancel each other")
{
    const HistoryFile file;
    prepare(file, [](HistoryStore& store) {
        for (const char* text : {"а", "аб", "б"})
            REQUIRE(store.add(textCopy(QString::fromUtf8(text))));
    });
    HistoryService service(file.path());
    openService(service);
    QObject one;
    auto other = std::make_unique<QObject>();
    QStringList arrived;
    const auto ask = [&](const QString& words, QObject* context, const QString& name) {
        service.list(wordsQuery(words), {}, context, [&, name](const Result<ListPage>& page) {
            arrived << name + ": " + titles(valueOf(page).others).join(',');
        });
    };
    Occupied busy(service);
    ask("а", &one, "one");
    ask("а", other.get(), "other");
    ask("б", other.get(), "other");
    SECTION("both go on")
    {
        busy.release();
        QTest::qWait(300);
        CHECK(arrived == QStringList{"one: аб,а", "other: б,аб"});
    }
    SECTION("one wants nothing any more")
    {
        service.drop(other.get());
        busy.release();
        QTest::qWait(300);
        CHECK(arrived == QStringList{"one: аб,а"});
    }
    SECTION("one has gone")
    {
        other.reset();
        busy.release();
        QTest::qWait(300);
        CHECK(arrived == QStringList{"one: аб,а"});
    }
}

TEST_CASE("First page holds the pinned group and the newest others")
{
    const HistoryFile file;
    prepare(file, [](HistoryStore& store) {
        for (int i = 1; i <= 350; ++i) {
            const qint64 id = valueOf(store.add(textCopy(QString::number(i))));
            if (i <= 60 || i > 290) // also the newest ones, which must not empty the first page
                REQUIRE(store.setPinned(id, true));
        }
    });
    HistoryService service(file.path());
    openService(service);
    QObject context;
    std::optional<ListPage> page;
    const auto fetch = [&](const Cursor& cursor, std::optional<qint64> downTo = {}) {
        page.reset();
        service.list({}, cursor, &context, [&](const Result<ListPage>& result) { page = valueOf(result); }, downTo);
        REQUIRE(eventually([&] { return page.has_value(); }));
    };

    fetch({});
    CHECK(page->pinned.size() == 120);
    CHECK(page->pinned.first().title == u"350");
    REQUIRE(page->others.size() == 100);
    CHECK(page->others.first().title == u"290");
    QStringList others = titles(page->others);
    while (page->next) {
        fetch(*page->next);
        CHECK(page->pinned.isEmpty());
        others += titles(page->others);
    }
    REQUIRE(others.size() == 230);
    for (int i = 0; i < others.size(); ++i)
        CHECK(others[i] == QString::number(290 - i));

    // Read again down to a known entry in one go.
    qint64 position = 0;
    service.occupy([&](HistoryStore* store) { position = valueOf(store->page({}, 1'000))[270].position; });
    fetch({});
    fetch({}, position);
    CHECK(page->others.last().position <= position);
}

TEST_CASE("More pinned entries than one page holds")
{
    const HistoryFile file;
    prepare(file, [](HistoryStore& store) {
        StoreAccess::database(store).exec("PRAGMA synchronous = OFF");
        for (int i = 1; i <= 1'150; ++i) {
            const qint64 id = valueOf(store.add(textCopy(QString::number(i))));
            if (i > 20)
                REQUIRE(store.setPinned(id, true));
        }
    });
    HistoryService service(file.path());
    openService(service);
    QObject context;
    QStringList pinned, others;
    std::optional<Cursor> cursor = Cursor{};
    int pages = 0;
    while (cursor) {
        bool arrived = false;
        service.list({}, *cursor, &context, [&](const Result<ListPage>& result) {
            pinned += titles(valueOf(result).pinned);
            others += titles(valueOf(result).others);
            cursor = valueOf(result).next;
            arrived = true;
        });
        REQUIRE(eventually([&] { return arrived; }));
        REQUIRE(++pages < 10);
    }
    REQUIRE(pinned.size() == 1'130);
    CHECK(pinned.first() == u"1150");
    CHECK(pinned.last() == u"21");
    CHECK(QSet<QString>(pinned.begin(), pinned.end()).size() == 1'130);
    REQUIRE(others.size() == 20);
    CHECK(others.first() == u"20");
}

TEST_CASE("Destroyed context gets no answer")
{
    const HistoryFile file;
    HistoryService service(file.path());
    openService(service);
    bool answered = false, later = false;
    {
        QObject context;
        service.programs(&context, [&](const auto&) { answered = true; });
    }
    service.programs(&service, [&](const auto&) { later = true; });
    REQUIRE(eventually([&] { return later; }));
    CHECK_FALSE(answered);
}

TEST_CASE("Ending finishes changes and drops the rest")
{
    const HistoryFile file;
    qint64 id = 0;
    prepare(file, [&](HistoryStore& store) { id = valueOf(store.add(textCopy("a"))); });
    std::atomic<bool> laterWork = false;
    bool answered = false;
    std::jthread releasing;
    {
        QObject context;
        HistoryService service(file.path());
        openService(service);
        CHECK_FALSE(service.hasWaitingChanges());
        auto gate = std::make_shared<std::binary_semaphore>(0);
        service.occupy([gate](HistoryStore*) { gate->acquire(); });
        service.occupy([&](HistoryStore*) { laterWork = true; }); // as unimportant as a search
        service.setPinned(id, true, &context, [&](const auto&) { answered = true; });
        CHECK(service.hasWaitingChanges());
        releasing = std::jthread([gate] {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            gate->release();
        });
    }
    CHECK_FALSE(answered);
    CHECK_FALSE(laterWork);
    CHECK(valueOf(file.open()->entry(id)).summary.pinned);
}

TEST_CASE("Damaged history is replaced without a window")
{
    const HistoryFile file;
    HistoryService service(file.path());
    openService(service);
    QObject context;
    std::optional<QString> kept;
    service.replaceDamaged(&context, [&](const Result<Opening>& result) { kept = valueOf(result).damagedFile; });
    REQUIRE(eventually([&] { return kept.has_value(); }));
    CHECK(QFileInfo::exists(*kept));
    bool listed = false;
    service.list({}, {}, &context, [&](const Result<ListPage>& page) { listed = page.ok(); });
    CHECK(eventually([&] { return listed; }));
}

TEST_CASE("History is rewritten when idle")
{
    const HistoryFile file;
    prepare(file, [](HistoryStore& store) {
        REQUIRE(store.add(textCopy("stays")));
        REQUIRE(store.erase(valueOf(store.remove({valueOf(store.add(textCopy("goes")))}))));
        REQUIRE(valueOf(store.isRewriteDue()));
    });
    const ino_t before = inodeOf(file.path());
    {
        HistoryService service(file.path());
        service.setIdleTime(1'000);
        openService(service);
        QObject context;
        // Every request starts the idle time again.
        for (int i = 0; i < 12; ++i) {
            QTest::qWait(100);
            service.programs(&context, [](const auto&) {});
        }
        CHECK(inodeOf(file.path()) == before);
        CHECK(eventually([&] { return inodeOf(file.path()) != before; }));
        CHECK_FALSE(service.hasWaitingChanges());
    }
    const auto store = file.open();
    CHECK_FALSE(valueOf(store->isRewriteDue()));
    CHECK(titles(listed(*store)) == QStringList{"stays"});
}

TEST_CASE("Rewrite gives way to other work")
{
    const HistoryFile file;
    prepare(file, [](HistoryStore& store) {
        REQUIRE(store.add(textCopy("stays")));
        REQUIRE(store.erase(valueOf(store.remove({valueOf(store.add(textCopy("goes")))}))));
    });
    auto running = std::make_shared<std::binary_semaphore>(0);
    auto goOn = std::make_shared<std::binary_semaphore>(0);
    std::jthread releasing;
    {
        HistoryService service(file.path());
        service.setIdleTime(50);
        openService(service);
        service.occupy([=](HistoryStore* store) {
            StoreAccess::onRewriteStep(*store, [=](RewriteStep step) {
                if (step == RewriteStep::Copied) {
                    running->release();
                    goOn->acquire();
                }
            });
        });
        REQUIRE(eventually([&] { return running->try_acquire(); }));

        SECTION("a list is asked for")
        {
            service.setIdleTime(60'000);
            QStringList arrived;
            service.list({}, {}, &service, [&](const Result<ListPage>& page) { arrived = titles(valueOf(page).others); });
            goOn->release();
            CHECK(eventually([&] { return arrived == QStringList{"stays"}; }));
        }
        SECTION("the program ends")
        {
            CHECK_FALSE(service.hasWaitingChanges());
            releasing = std::jthread([=] {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                goOn->release();
            });
        }
    }
    const auto store = file.open();
    CHECK(valueOf(store->isRewriteDue()));
    CHECK(titles(listed(*store)) == QStringList{"stays"});
}

TEST_CASE("Contents of rows do not put off the rewrite")
{
    const HistoryFile file;
    qint64 picture = 0, files = 0;
    prepare(file, [&](HistoryStore& store) {
        NewEntry copy;
        copy.formats = {{"text/html", "<img>"}, {"image/png", "pixels"}};
        copy.imageSize = QSize(30, 20);
        picture = valueOf(store.add(copy));
        NewEntry many;
        for (int i = 0; i < 250; ++i)
            many.files << FileDetails{"file:///a/" + QByteArray::number(i), false, i, i};
        files = valueOf(store.add(many));
        REQUIRE(store.erase(valueOf(store.remove({valueOf(store.add(textCopy("goes")))}))));
    });
    const ino_t before = inodeOf(file.path());
    HistoryService service(file.path());
    service.setIdleTime(500, 50);
    openService(service);
    QByteArray pixels;
    qsizetype count = 0;
    QElapsedTimer clock;
    clock.start();
    while (inodeOf(file.path()) == before && clock.elapsed() < 5'000) {
        service.rowContents(picture, &service, [&](const Result<RowSource>& source) { pixels = valueOf(source).picture; });
        service.rowContents(files, &service, [&](const Result<RowSource>& source) { count = valueOf(source).files.size(); });
        QTest::qWait(150); // shorter than the idle time
    }
    CHECK(inodeOf(file.path()) != before);
    CHECK(pixels == "pixels");
    CHECK(count == 200); // more are never shown
}

TEST_CASE("Steady copying does not put off the rewrite")
{
    const HistoryFile file;
    prepare(file, [](HistoryStore& store) {
        REQUIRE(store.erase(valueOf(store.remove({valueOf(store.add(textCopy("goes")))}))));
    });
    const ino_t before = inodeOf(file.path());
    HistoryService service(file.path());
    service.setIdleTime(1'000, 200);
    openService(service);
    auto running = std::make_shared<std::binary_semaphore>(0);
    auto goOn = std::make_shared<std::binary_semaphore>(0);
    service.occupy([=, isFirst = true](HistoryStore* store) {
        StoreAccess::onRewriteStep(*store, [=](RewriteStep step) mutable {
            if (step == RewriteStep::Copied && std::exchange(isFirst, false)) {
                running->release();
                goOn->acquire();
            }
        });
    });
    QStringList expected;
    int saved = 0;
    const auto copy = [&] {
        const QString text = "copy " + QString::number(expected.size());
        expected.prepend(text);
        service.add(textCopy(text), &service, [&](const Result<qint64>& id) { saved += id.ok(); });
    };
    for (int i = 0; i < 10 && !running->try_acquire(); ++i) {
        copy();
        QTest::qWait(400);
        REQUIRE(i < 9); // else the rewrite has not begun
    }
    REQUIRE(saved == expected.size());
    CHECK(inodeOf(file.path()) == before);

    copy(); // during the rewrite
    goOn->release();
    CHECK(eventually([&] { return saved == expected.size(); }, 300));
    for (int i = 0; i < 5 && inodeOf(file.path()) == before; ++i) {
        QTest::qWait(400);
        copy();
    }
    CHECK(inodeOf(file.path()) != before);
    REQUIRE(eventually([&] { return saved == expected.size(); }));
    bool isDue = true;
    QStringList kept;
    std::binary_semaphore done(0);
    service.occupy([&](HistoryStore* store) {
        isDue = valueOf(store->isRewriteDue());
        kept = titles(listed(*store));
        done.release();
    });
    done.acquire();
    CHECK_FALSE(isDue);
    CHECK(kept == expected);
}

TEST_CASE("Counts by program do not put off the rewrite")
{
    const HistoryFile file;
    prepare(file, [](HistoryStore& store) {
        NewEntry copy = textCopy("stays");
        copy.program = Program{"a", "A"};
        REQUIRE(store.add(copy));
        REQUIRE(store.erase(valueOf(store.remove({valueOf(store.add(textCopy("goes")))}))));
    });
    const ino_t before = inodeOf(file.path());
    HistoryService service(file.path());
    service.setIdleTime(500, 50);
    openService(service);
    QList<HistoryStore::ProgramCount> counts;
    QElapsedTimer clock;
    clock.start();
    while (inodeOf(file.path()) == before && clock.elapsed() < 5'000) {
        service.programCounts(&service, [&](const auto& result) { counts = valueOf(result); });
        QTest::qWait(150); // shorter than the idle time
    }
    CHECK(inodeOf(file.path()) != before);
    REQUIRE(counts.size() == 1);
    CHECK(counts.first().program == Program{"a", "A"});
    CHECK(counts.first().entries == 1);
}
