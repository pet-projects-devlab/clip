#include "reader_fixture.hpp"

#include <QDir>
#include <QTemporaryDir>

#include <fcntl.h>

using namespace clip;
using namespace clip::handover;
using namespace clip::recorder;
using namespace clip::test;

TEST_CASE("One picture format is taken")
{
    DisplayReading reading;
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
    DisplayReading reading;
    Offering offer({"--png", "40x30", "--text", "1\t2\n3\t4\n", "--html", "<table><tr><td>1</table>"});
    reading.wait(1);
    CHECK_FALSE(offer.requests().contains("image/png"));
    CHECK(names(reading.newest().formats) == QByteArrayList{"text/plain;charset=utf-8", "text/html"});
}

TEST_CASE("Picture beside blank text is taken")
{
    DisplayReading reading;
    const Offering offer({"--text", " \n", "--png", "40x30"});
    reading.wait(1);
    CHECK(reading.newest().summary.type == EntryType::Image);
    CHECK(reading.newest().summary.imageSize == QSize(40, 30));
}

TEST_CASE("Text made from formatting")
{
    DisplayReading reading;
    const QString html = "<p>Договор <b>№ 45</b></p>";
    const Offering offer({"--html", html});
    reading.wait(1);
    const Entry entry = reading.newest();
    CHECK(entry.formats.first() == Format{"text/html", html.toUtf8()});
    CHECK(entry.summary.title == u"Договор № 45");
    CHECK(listed(*reading.store, {.words = "договор"}).size() == 1);

    // A picture beside the formatting stays a picture.
    const Offering picture({"--html", "<img src='x'>text", "--png", "4x3"});
    reading.wait(2);
    CHECK(reading.newest().summary.type == EntryType::Image);
}

TEST_CASE("Blank text is not recorded")
{
    DisplayReading reading;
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

    DisplayReading reading;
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
