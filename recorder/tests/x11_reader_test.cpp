#include "reader_fixture.hpp"
#include "recording_fixture.hpp"

#include <QDir>
#include <QTemporaryDir>

#include <fcntl.h>

using namespace clip;
using namespace clip::handover;
using namespace clip::recorder;
using namespace clip::test;

TEST_CASE("One picture format is taken")
{
    ClipRecording reading;
    Offering offer({"--format", "image/bmp=BM", "--png", "40x30", "--format", "image/jpeg=x"});
    reading.wait(1);
    CHECK(offer.requests() == QByteArrayList{"image/png"});
    const Entry entry = reading.newest();
    CHECK(entry.summary.type == EntryType::Image);
    CHECK(entry.summary.imageSize == QSize(40, 30));
    CHECK(names(entry.formats) == QByteArrayList{"image/png"});

    Offering other({"--format", "image/jpeg=x", "--format", "image/bmp=BM"}); // the first one if there is no PNG
    reading.wait(2);
    CHECK(other.requests() == QByteArrayList{"image/jpeg"});
}

TEST_CASE("Picture beside text is left out")
{
    ClipRecording reading;
    Offering offer({"--png", "40x30", "--text", "1\t2\n3\t4\n", "--html", "<table><tr><td>1</table>"});
    reading.wait(1);
    CHECK_FALSE(offer.requests().contains("image/png"));
    CHECK(names(reading.newest().formats) == QByteArrayList{"text/plain;charset=utf-8", "text/html"});
}

TEST_CASE("Picture beside blank text is taken")
{
    ClipRecording reading;
    const Offering offer({"--text", " \n", "--png", "40x30"});
    reading.wait(1);
    CHECK(reading.newest().summary.type == EntryType::Image);
    CHECK(reading.newest().summary.imageSize == QSize(40, 30));
}

TEST_CASE("Text made from formatting")
{
    ClipRecording reading;
    const QString html = "<p>Договор <b>№ 45</b></p>";
    const Offering offer({"--html", html});
    reading.wait(1);
    const Entry entry = reading.newest();
    CHECK(entry.formats.first() == Format{"text/html", html.toUtf8()});
    CHECK(entry.summary.title == u"Договор № 45");
    CHECK(reading.found("договор") == 1);

    // A picture beside the formatting stays a picture.
    const Offering picture({"--html", "<img src='x'>text", "--png", "4x3"});
    reading.wait(2);
    CHECK(reading.newest().summary.type == EntryType::Image);
}

TEST_CASE("Blank text is not recorded")
{
    ClipRecording reading;
    const Offering spaces({"--text", " \n\t\u00a0\n"});
    reading.wait(1);
    const Offering formatted({"--text", " ", "--html", "<p> &nbsp;</p>", "--rtf", "{\\rtf1  }"});
    reading.wait(2);
    const Offering onlyFormatting({"--html", "<p> </p>"});
    reading.wait(3);
    CHECK(reading.results == QList<ReadingResult>(3, ReadingResult::Nothing));
    CHECK(reading.listed().isEmpty());
    CHECK(reading.problems.isEmpty());
}

TEST_CASE("Copied files are recorded")
{
    const QTemporaryDir folder;
    const auto make = [&](const QByteArray& name) {
        const int file = ::open((QFile::encodeName(folder.path()) + '/' + name).constData(), O_CREAT | O_WRONLY, 0600);
        REQUIRE(file >= 0);
        REQUIRE(::write(file, "unique contents", 15) == 15);
        ::close(file);
    };
    make("a b.txt");
    make("\xff.txt");
    REQUIRE(QDir(folder.path()).mkdir("sub"));
    const QString base = "file://" + folder.path() + '/';

    ClipRecording reading;
    const Offering offer({"--files", base + "a%20b.txt", base + "sub", base + "%FF.txt", "--text", folder.path() + "/a b.txt"});
    reading.wait(1);
    const Entry entry = reading.newest();
    CHECK(entry.summary.type == EntryType::Files);
    REQUIRE(entry.files.size() == 3);
    const QByteArrayList expected{(base + "a%20b.txt").toUtf8(), (base + "sub").toUtf8(), (base + "%FF.txt").toUtf8()};
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (int i = 0; i < 3; ++i) {
        INFO(i);
        CHECK(entry.files[i].uri == expected[i]);
        CHECK(entry.files[i].isFolder == (i == 1));
        CHECK((i == 1 || entry.files[i].size == 15));
        CHECK(std::abs(entry.files[i].modifiedMs.value_or(0) - now) < 60'000);
    }
    for (const Format& format : entry.formats)
        CHECK_FALSE(format.data.contains("unique contents"));

    // GNOME's own list, and one that the file is gone from.
    const Offering gnome({"--format", "x-special/gnome-copied-files=copy\n" + base + "gone\n" + base + "sub"});
    reading.wait(2);
    const Entry second = reading.newest();
    REQUIRE(second.files.size() == 2);
    CHECK((second.files.first() == FileDetails{(base + "gone").toUtf8(), {}, {}, {}}));
    CHECK(second.files.last().isFolder == true);
}

namespace {

const QStringList refillMark{"--format", "application/x-kde-onlyReplaceEmpty=1"};
const QByteArray secretMark = "x-kde-passwordManagerHint";

} // namespace

TEST_CASE("Web addresses are not files")
{
    ClipRecording reading;
    const Offering offer({"--files", "https://example.org/a", "--text", "https://example.org/a"});
    reading.wait(1);
    CHECK(reading.newest().summary.type == EntryType::Link);
    CHECK(reading.newest().files.isEmpty());
}

TEST_CASE("Mouse selection is not recorded")
{
    ClipRecording reading;
    const Offering copied({"--text", "copied"});
    reading.wait(1);
    Offering selected({"--text", "selected", "--primary"});
    QTest::qWait(300);
    CHECK(selected.requests().isEmpty());
    CHECK(reading.results.size() == 1);
    CHECK(reading.newest().summary.title == u"copied");
}

TEST_CASE("Marked password is never read")
{
    ClipRecording reading;
    Offering offer({"--text", "hunter2", "--html", "<b>hunter2</b>", "--mark", "secret"});
    reading.wait(1);
    CHECK(offer.requests() == QByteArrayList{secretMark});
    CHECK(reading.results.first() == ReadingResult::KeptOut);
    CHECK(reading.listed().isEmpty());
    CHECK(reading.problems.isEmpty());
}

TEST_CASE("Marked password while earlier copies wait")
{
    ClipRecording reading;
    Database other(reading.file.path(), SQLITE_OPEN_READWRITE);
    other.exec("BEGIN IMMEDIATE");
    const Offering first({"--text", "first"});
    REQUIRE(eventually([&] { return reading.results.size() == 1; }));
    Offering offer({"--text", "hunter2", "--mark", "secret"});
    REQUIRE(eventually([&] { return reading.results.size() == 2; }));
    CHECK(offer.requests() == QByteArrayList{secretMark});
    CHECK(reading.copies.size() == 1);
    other.exec("ROLLBACK");
    CHECK(reading.saved());
    CHECK(reading.titles() == QStringList{"first"});
    CHECK_FALSE(reading.file.allBytes().contains("hunter2"));
}

TEST_CASE("Unreadable mark counts as a password")
{
    ClipRecording reading;
    Offering offer({"--text", "hunter2", "--silent", secretMark});
    reading.wait(1);
    CHECK(offer.requests() == QByteArrayList{secretMark});
    CHECK(reading.listed().isEmpty());
}

TEST_CASE("Other mark values are ordinary copies")
{
    ClipRecording reading;
    const Offering offer({"--text", "ordinary", "--mark", "public"});
    reading.wait(1);
    CHECK(reading.newest().summary.title == u"ordinary");
}

TEST_CASE("Refill by Klipper is ignored")
{
    ClipRecording reading;
    {
        const Offering offer({"--text", "text"});
        reading.wait(1);
    }
    Offering refill(QStringList{"--text", "text"} + refillMark);
    QTest::qWait(300);
    CHECK(refill.requests().isEmpty());
    Offering synchronised({"--text", "other", "--format", "application/x-kde-syncselection=1"});
    QTest::qWait(300);
    CHECK(synchronised.requests().isEmpty());
    CHECK(reading.copies.size() == 1);
}

TEST_CASE("Refill after a failed reading is recorded")
{
    ClipRecording reading;
    {
        const Offering offer({"--text", "text", "--silent", "text/plain;charset=utf-8"});
        REQUIRE(eventually([&] { return reading.readings > 0; }));
    }
    const Offering refill(QStringList{"--text", "text"} + refillMark);
    reading.wait(2);
    CHECK(reading.results == QList<ReadingResult>{ReadingResult::Failed, ReadingResult::Taken});
    CHECK(reading.newest().summary.title == u"text");
}

TEST_CASE("Refill after an unreadable mark is ignored")
{
    ClipRecording reading;
    {
        const Offering offer({"--text", "hunter2", "--silent", secretMark});
        REQUIRE(eventually([&] { return reading.readings > 0; }));
    }
    Offering refill(QStringList{"--text", "hunter2"} + refillMark);
    QTest::qWait(300);
    CHECK(refill.requests().isEmpty());
    CHECK(reading.listed().isEmpty());
}

TEST_CASE("Refill without a known original is kept out")
{
    const QStringList refill = QStringList{"--text", "unknown"} + refillMark;
    DisplayReading reading;
    SECTION("present at the start")
    {
        Offering offer(refill);
        reading.reader.begin({});
        QTest::qWait(300);
        CHECK(offer.requests().isEmpty());
    }
    SECTION("first change after the start")
    {
        reading.reader.begin({});
        Offering offer(refill);
        QTest::qWait(300);
        CHECK(offer.requests().isEmpty());
    }
    SECTION("after a copy made during a pause")
    {
        reading.reader.begin({});
        reading.reader.setPaused(true);
        {
            Offering paused({"--text", "unknown"});
            QTest::qWait(300);
            CHECK(paused.requests().isEmpty());
        }
        reading.reader.setPaused(false);
        Offering offer(refill);
        QTest::qWait(300);
        CHECK(offer.requests().isEmpty());
    }
    CHECK(reading.listed().isEmpty());
}

TEST_CASE("Outcomes on the display")
{
    KguiSource source;
    const auto read = [&](const QByteArray& name) {
        QTest::qWait(100);
        source.offer();
        return source.read(name, 1024 * 1024, QDeadlineTimer(10'000)).outcome;
    };
    const QByteArray text = "text/plain;charset=utf-8";
    {
        const Offering offer({"--text", "a", "--size", "2", "--html", "", "--silent", "own"});
        CHECK(read(text) == Outcome::TooLarge);
        CHECK(read("text/html") == Outcome::Empty);
        CHECK(read("own") == Outcome::NoAnswer);
        source.offer();
        CHECK(source.read(text, 10, QDeadlineTimer(0)).outcome == Outcome::NoAnswer);
    }
    const Offering offer({"--text", "a"});
    CHECK(read(text) == Outcome::Complete);
    source.offer();
    bool isTold = false;
    source.setListener([&](const Change&) { isTold = true; });
    const Offering next({"--text", "b"});
    REQUIRE(eventually([&] { return isTold; }));
    CHECK(source.read(text, 10, QDeadlineTimer(10'000)).outcome == Outcome::Gone); // not the next program's text
}
