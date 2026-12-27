#include "recording_fixture.hpp"

#include "main_window.hpp"

#include <QElapsedTimer>
#include <QLabel>

using namespace clip;
using namespace clip::app;
using namespace clip::handover;
using namespace clip::test;

namespace {

QStringList numbered(const QString& text, int from, int to)
{
    QStringList result;
    for (int i = from; i >= to; --i)
        result << text + ' ' + QString::number(i);
    return result;
}

} // namespace

TEST_CASE("Formats of a copy are recorded")
{
    ClipRecording clip;
    const qint64 before = QDateTime::currentMSecsSinceEpoch();
    const Offering offer({"--text", "Договор № 45", "--format", "text/html=<b>\\xff\\xfe</b>", "--rtf", "{\\rtf1 x}", "--format",
                          "application/x-openoffice-embed-source-xml;windows_formatname=\"Star Embed Source (XML)\"=PK\\x00\\x01",
                          "--format", "application/x-openoffice-objectdescriptor-xml;typename=\"calc8\"=\\x00d"});
    CHECK(eventually([&] { return !clip.copies.isEmpty() && clip.recording->waitingCopies() == 0; }, 1'000));
    const Entry entry = clip.newest();
    CHECK(entry.formats == clip.copies.first().formats);
    REQUIRE(entry.formats.size() == 5);
    CHECK(entry.formats[0] == Format{"text/plain;charset=utf-8", "Договор № 45"});
    CHECK(entry.formats[1] == Format{"text/html", "<b>\xff\xfe</b>"});
    CHECK(entry.formats[2] == Format{"text/rtf", "{\\rtf1 x}"});
    CHECK(entry.formats[3].name.startsWith("application/x-openoffice-embed-source-xml"));
    CHECK(entry.formats[4].name.startsWith("application/x-openoffice-objectdescriptor-xml"));
    CHECK(entry.summary.lastCopiedMs >= before);
    CHECK(entry.summary.lastCopiedMs <= before + 1'000);
}

TEST_CASE("Copies while the history cannot be written")
{
    CHECK(Recording::Settings().saveAgainMs <= 5'000);
    ClipRecording clip;
    SECTION("because it is locked")
    {
        Database other(clip.file.path(), SQLITE_OPEN_READWRITE);
        other.exec("BEGIN IMMEDIATE");
        const Offering first({"--text", "one"});
        REQUIRE(eventually([&] { return clip.copies.size() == 1; }));
        const Offering second({"--text", "two"});
        CHECK(eventually([&] { return clip.recording->trouble() == StoreError::Busy; }));
        CHECK(clip.recording->waitingCopies() == 2);
        CHECK(clip.listed().isEmpty());
        other.exec("ROLLBACK");
        CHECK(clip.saved());
        CHECK(clip.titles() == QStringList{"two", "one"});
    }
    SECTION("because the disk is full")
    {
        clip.inStore([](HistoryStore& store) { StoreAccess::database(store).number("PRAGMA max_page_count = 1"); });
        const Offering first({"--text", QString("large ").repeated(10'000)});
        REQUIRE(eventually([&] { return clip.copies.size() == 1; }));
        const Offering second({"--text", "small"});
        CHECK(eventually([&] { return clip.recording->trouble() == StoreError::DiskFull; }));
        QTest::qWait(500);
        CHECK(clip.recording->waitingCopies() == 2);
        clip.inStore([](HistoryStore& store) { StoreAccess::database(store).number("PRAGMA max_page_count = 1000000"); });
        CHECK(clip.saved());
        CHECK(clip.titles().value(0) == u"small");
        CHECK(clip.titles().size() == 2);
    }
    CHECK_FALSE(clip.recording->trouble());
    CHECK(clip.recording->report() == Recording::Report());
}

TEST_CASE("History that cannot be opened at the start")
{
    ClipRecording clip(ClipRecording::Later);
    clip.file.open();
    setMode(clip.file.folder(), 0);
    clip.start();
    CHECK(clip.recording->trouble() == StoreError::NoAccess);
    const Offering offer({"--text", "kept"});
    REQUIRE(eventually([&] { return clip.copies.size() == 1; }));
    setMode(clip.file.folder(), 0700);
    CHECK(clip.saved());
    CHECK(clip.titles() == QStringList{"kept"});
    CHECK_FALSE(clip.recording->trouble());
}

TEST_CASE("Content present at the start")
{
    ClipRecording clip(ClipRecording::Later);
    {
        const auto store = clip.file.open();
        REQUIRE(store->add(textCopy("earlier", 500)));
        REQUIRE(store->add(textCopy("newest", 1'000)));
    }
    {
        const Offering offer({"--text", "newest", "--html", "<b>newest</b>"}); // by Klipper, with other formats
        clip.start();
        clip.wait(1);
        REQUIRE(clip.titles() == QStringList{"newest", "earlier"});
        CHECK(clip.listed().first().lastCopiedMs == 1'000);
        clip.stop();
    }
    clip.results.clear();
    const Offering offer({"--text", "new"});
    clip.start();
    clip.wait(1);
    CHECK(clip.titles() == QStringList{"new", "newest", "earlier"});
}

TEST_CASE("Damage without a window")
{
    ClipRecording clip(ClipRecording::Later);
    {
        const auto store = clip.file.open();
        for (int i = 0; i < 30; ++i)
            REQUIRE(store->add(textCopy(QString::number(i).repeated(2'000))));
    }
    clip.create();
    SchemeSource scheme;
    MainWindow window(*clip.service, scheme, Wording(Language::English), [] { return QDateTime::currentDateTime(); }, {});
    window.openHistory();
    REQUIRE(eventually([&] { return clip.isReady; }, 10'000));
    clip.inStore([](HistoryStore& store) { StoreAccess::database(store).exec("PRAGMA shrink_memory"); });
    overwrite(clip.file.path(), 4'096, QByteArray(bytesOf(clip.file.path()).size() - 4'096, '\xff'));

    const Offering offer({"--text", "after the damage"});
    bool isOpenedEarly = false;
    SECTION("the window is opened later") {}
    SECTION("the window is just being opened")
    {
        REQUIRE(eventually([&] { return !clip.copies.isEmpty(); }));
        window.showFresh();
        isOpenedEarly = true;
    }
    REQUIRE(eventually([&] { return !clip.copies.isEmpty() && clip.recording->waitingCopies() == 0; }));
    CHECK(clip.titles() == QStringList{"after the damage"});
    if (!isOpenedEarly)
        window.showFresh();
    QString kept;
    for (const QString& name : clip.file.names()) {
        if (name.contains(".damaged-"))
            kept = clip.file.folder() + '/' + name;
    }
    REQUIRE_FALSE(kept.isEmpty());
    const auto* notice = window.findChild<QLabel*>("setAside");
    REQUIRE(notice);
    CHECK(eventually([&] { return notice->isVisible() && window.isUpToDate(); }));
    CHECK(notice->text().contains(kept));
    const auto* damage = window.findChild<QLabel*>("damageFound");
    CHECK((!damage || !damage->isVisible()));
}

TEST_CASE("Copy that cannot be saved")
{
    ClipRecording clip;
    clip.service->failNext(StoreError::Failed, 3);
    const Offering first({"--text", "never"});
    REQUIRE(eventually([&] { return clip.copies.size() == 1; }));
    const Offering second({"--text", "next"});
    REQUIRE(eventually([&] { return clip.copies.size() == 2; }));
    CHECK(clip.saved());
    CHECK(clip.titles() == QStringList{"next"});
    Recording::Report expected;
    expected.notSaved = 1;
    CHECK(clip.recording->report() == expected);
}

TEST_CASE("No recorder with a history from a newer Clip")
{
    ClipRecording clip(ClipRecording::Later);
    StoreAccess::database(*clip.file.open()).exec("PRAGMA user_version = 99");
    clip.create();
    clip.service->open(clip.service.get(), {});
    CHECK(eventually([&] { return clip.recording->trouble() == StoreError::NewerVersion; }));
    QTest::qWait(1'000);
    CHECK(clip.recording->recorderPid() == 0);

    Database(clip.file.path(), SQLITE_OPEN_READWRITE).exec("PRAGMA user_version = 1");
    clip.service->open(clip.service.get(), {}); // what "try again" in the window does
    CHECK(eventually([&] { return clip.isReady; }, 10'000));
    CHECK_FALSE(clip.recording->trouble());
}

TEST_CASE("Too many copies wait for the history")
{
    qputenv("CLIP_TEST_TIMES", "changes=1000000");
    ClipRecording clip;
    qunsetenv("CLIP_TEST_TIMES");
    clip.inStore([](HistoryStore& store) { StoreAccess::database(store).exec("PRAGMA synchronous = OFF"); });
    Database other(clip.file.path(), SQLITE_OPEN_READWRITE);
    other.exec("BEGIN IMMEDIATE");
    const Offering offer({"--text", "text", "--loop", "--rapid", "1005", "0"});
    REQUIRE(eventually([&] { return clip.copies.size() == 1'005; }, 60'000));
    CHECK(clip.recording->waitingCopies() == 1'000);
    QTest::qWait(2'500); // else a copy that is just being saved can still get in although its place is taken
    other.exec("ROLLBACK");
    CHECK(clip.saved(60'000));
    CHECK(clip.titles() == numbered("text", 1'005, 6));
    CHECK(clip.recording->report().lost == 5);
}
