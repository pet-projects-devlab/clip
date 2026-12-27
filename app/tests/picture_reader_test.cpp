#include "picture_reader.hpp"
#include "file_watch.hpp"
#include "helpers.hpp"
#include "file_fixture.hpp"
#include "picture_view.hpp"
#include "pictures.hpp"
#include "printing.hpp"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>

#include <atomic>
#include <new>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

// A reader that counts how often it was asked for pixels, and keeps what it has delivered.
class ReaderTest {
public:
    QTemporaryDir folder;
    std::atomic<int> decodings = 0;
    QObject context;
    std::vector<std::pair<qint64, QImage>> delivered;
    std::unique_ptr<PictureReader> reader;

    explicit ReaderTest(const Decode& decode = decodePicture, const FreeMemory& free = availableMemory, int limitMs = 10'000)
    {
        reader = std::make_unique<PictureReader>(folder.path(), [this, decode](QImageReader& source) { ++decodings; return decode(source); },
                                                 free, limitMs);
    }
    void ask(qint64 entry, const QByteArray& data, QSize box = {100, 100}, bool isSelected = false)
    {
        reader->read({entry, data, box, isSelected}, &context, [this, entry](const QImage& image) { delivered.emplace_back(entry, image); });
    }
    [[nodiscard]] bool waitFor(std::size_t count, int ms = 20'000) { return QTest::qWaitFor([&] { return delivered.size() >= count; }, ms); }
    QImage read(const QByteArray& data, QSize box = {100, 100})
    {
        delivered.clear();
        ask(1, data, box);
        REQUIRE(waitFor(1));
        return delivered.front().second;
    }
    QStringList marks() const { return QDir(folder.path()).entryList(QDir::Files | QDir::Hidden); }
};

// Goes on until somebody wants it to stop.
QImage endless(QImageReader& reader)
{
    while (reader.device()->seek(0) && !reader.device()->read(1).isEmpty())
        QThread::msleep(1);
    return filled({1, 1}, Qt::red); // like a decoder that takes the end of the data for the end of the picture
}

const QSize endlessSize(33, 33);
QImage endlessIfMarked(QImageReader& reader) { return reader.size() == endlessSize ? endless(reader) : decodePicture(reader); }

} // namespace

TEST_CASE("Picture under a wrong name")
{
    // The name is not even asked for: only the first bytes count.
    ReaderTest test;
    for (const char* format : {"jpg", "png", "bmp"}) {
        INFO(format);
        const QImage image = test.read(encoded(filled({40, 30}, QColor(200, 30, 30)), format));
        CHECK(image.size() == QSize(40, 30));
        CHECK(std::abs(image.pixelColor(20, 15).red() - 200) < 10);
    }
    const QByteArray gif = bytesOf("GIF89a\x02\0\x03\0\x80\0\0" "\0\0\0\xff\0\0" ",\0\0\0\0\x02\0\x03\0\0" "\x02\x04\x4c\x12\x11\x05\0;");
    CHECK(test.read(gif).size() == QSize(2, 3));
    CHECK(test.read(gif).pixelColor(1, 2) == QColor(Qt::red));
    CHECK(pictureFormatOf(gif) == PictureFormat::Gif);
    CHECK(pictureFormatOf(encoded(filled({4, 3}, Qt::red), "jpg")) == PictureFormat::Jpeg);
    CHECK(pictureFormatOf(webp()) == PictureFormat::Unknown);
    CHECK(pictureFormatOf({}) == PictureFormat::Unknown);
}

TEST_CASE("Pictures are reduced to the box and never enlarged")
{
    ReaderTest test;
    CHECK(test.read(pngOf({1600, 1200}), {74, 50}).size() == QSize(67, 50));
    CHECK(test.read(encoded(filled({1600, 1200}, Qt::red), "jpg"), {74, 50}).size() == QSize(67, 50));
    CHECK(test.read(pngOf({1080, 20'000}), {74, 50}).size() == QSize(3, 50));
    CHECK(test.read(pngOf({20'000, 10}), {74, 50}).size() == QSize(74, 1));
    CHECK(test.read(pngOf({20, 20}), {74, 50}).size() == QSize(20, 20));
    // Turned by the mark of the camera.
    CHECK(test.read(turnedJpeg({400, 200})).size() == QSize(50, 100));
    CHECK(test.read(turnedJpeg({40, 20})).size() == QSize(20, 40));
    // The largest one that is allowed.
    CHECK(test.read(encoded(filled({8'000, 8'000}, Qt::black, QImage::Format_Mono), "png")).size() == QSize(100, 100));
}

TEST_CASE("Damaged pictures do no harm")
{
    // The pixels begin behind the end, just behind it, and in the middle.
    ReaderTest test;
    const QByteArray bmp = bmpWithPixelsAt(54);
    for (const quint32 place : {0x7fffff00u, 0xffffff00u, static_cast<quint32>(bmp.size()) + 1, static_cast<quint32>(bmp.size()), 200u}) {
        INFO(place);
        test.read(bmpWithPixelsAt(place));
        CHECK(test.marks().isEmpty());
    }
    CHECK(test.read(encoded(filled({9, 9}, Qt::red), "bmp")).size() == QSize(9, 9));

    // Small pictures of each format with some bytes changed at random. A small memory keeps out the large sizes this gives.
    ReaderTest changed(decodePicture, [] { return 100'000'000; }, 500);
    QImage colours(24, 16, QImage::Format_ARGB32);
    for (int i = 0; i < 24 * 16; ++i)
        colours.setPixelColor(i % 24, i / 24, QColor::fromHsv(i % 360, 200, 200, 255 - i % 100));
    const QByteArray gif = bytesOf("GIF89a\x01\0\x01\0\x80\0\0\xff\0\0\0\0\xff,\0\0\0\0\x01\0\x01\0\0\x02\x02\x44\x01\0;");
    QRandomGenerator random(1);
    for (const QByteArray& picture : {encoded(colours, "png"), encoded(colours, "jpg"), encoded(colours, "jpg", true), encoded(colours, "bmp"), gif}) {
        REQUIRE_FALSE(changed.read(picture).isNull());
        for (int i = 0; i < 400; ++i) {
            QByteArray data = picture;
            for (int bytes = random.bounded(1, 5); bytes > 0; --bytes)
                data[random.bounded(3, i % 2 ? std::min<int>(60, data.size()) : data.size())] = static_cast<char>(random.bounded(256));
            changed.read(i % 5 ? data : data.first(random.bounded(data.size())));
        }
    }
    CHECK(changed.marks().isEmpty());
}

TEST_CASE("Texts in a picture take no memory")
{
    const auto mostUsed = [] {
        QFile file("/proc/self/status");
        REQUIRE(file.open(QIODevice::ReadOnly));
        for (const QByteArray& line : file.readAll().split('\n')) {
            if (line.startsWith("VmHWM:"))
                return line.simplified().split(' ')[1].toLongLong() / 1'000;
        }
        return qint64(0);
    };
    ReaderTest test;
    const QByteArray data = pngWithHugeTexts({9, 9}, 150);
    REQUIRE(data.size() < 2'000'000);
    REQUIRE(test.read(pngOf({9, 9})).size() == QSize(9, 9));
    const qint64 before = mostUsed();
    CHECK(test.read(data).size() == QSize(9, 9)); // it is shown all the same
    CHECK(mostUsed() - before < 100);
    // Texts that are cut off or claim a wrong length.
    CHECK(test.read(data.first(5'000)).isNull());
    QByteArray wrong = data;
    qToBigEndian(0xfffffff0u, wrong.data() + pngBegin + pngHeader);
    CHECK(test.read(wrong).isNull());
}

TEST_CASE("Pictures that cannot be shown")
{
    const QTemporaryDir named;
    const QByteArray file = QFile::encodeName(named.path()) + "/other.png";
    QFile other(file);
    REQUIRE(other.open(QIODevice::WriteOnly));
    other.write(pngOf({9, 9}));
    other.close();
    QByteArray noise(5'000, Qt::Uninitialized);
    QRandomGenerator(1).generate(noise.begin(), noise.end());

    ReaderTest test;
    const FileWatch watch(named.path());
    const std::pair<const char*, QByteArray> pictures[] = {
        {"100000 x 100000", pngClaiming(100'000, 100'000)},
        {"8001 x 8000", pngClaiming(8'001, 8'000)},
        {"cut off in the header", pngOf({9, 9}).first(20)},
        {"only the first bytes", pngOf({9, 9}).first(8)},
        {"WebP", webp()},
        {"SVG", "<svg xmlns='http://www.w3.org/2000/svg' width='9' height='9'><image href='file://" + file + "' width='9' height='9'/></svg>"},
        {"random", noise},
        {"nothing", {}},
    };
    for (const auto& [name, data] : pictures) {
        INFO(name);
        CHECK(test.read(data).isNull());
        CHECK(test.decodings == 0);
        CHECK(test.marks().isEmpty());
    }
    CHECK(watch.touched().isEmpty());
    // The pixels are asked for, but there are none.
    CHECK(test.read(pngClaiming(7'000, 7'000)).isNull());

    // In the window each has the icon and the note, and is copied as it is.
    WindowTest window;
    std::atomic<int> decodings = 0;
    window.outside.decode = [&](QImageReader& reader) { ++decodings; return decodePicture(reader); };
    prepare(window.file, [&](HistoryStore& store) {
        for (const auto& [name, data] : pictures) {
            if (!data.isEmpty())
                REQUIRE(store.add(pictureCopy(data, {9, 9})));
        }
    });
    window.open();
    const auto count = window.list().rowCount();
    REQUIRE(count == std::size(pictures) - 1);
    for (int row = 0; row < count; ++row) {
        const auto& [name, data] = pictures[count - 1 - row];
        INFO(name);
        window.view()->setCurrentIndex(window.list().index(row));
        REQUIRE(eventually([&] { return window.window->isPreviewUpToDate() && window.child("pictureNote")->isVisible(); }));
        CHECK(window.label("pictureNote") == u"Эту картинку нельзя показать, но можно скопировать и сохранить.");
        CHECK(window.child("pictureSymbol")->isVisible());
        CHECK_FALSE(window.child<PictureView>("picture")->hasPicture());
        CHECK(window.child("savePicture")->isVisible());
        window.click("copy");
        CHECK(eventually([&] { return pasted().value("image/png") == data; }));
    }
    CHECK(decodings == 0);
    CHECK(window.window->contents().pictureCount() == 0);
    CHECK(watch.touched().isEmpty());
}

TEST_CASE("Too little memory for a picture")
{
    const QByteArray large = pngOf({3'000, 3'000}), small = pngOf({30, 30});
    SECTION("the computer has not enough")
    {
        ReaderTest test(decodePicture, [] { return 100'000'000; });
        CHECK(test.read(large).isNull()); // 36 MB, a quarter more, and 64 MB as a reserve
        CHECK(test.decodings == 0);
        CHECK(test.read(small).size() == QSize(30, 30));
    }
    SECTION("taking it fails")
    {
        ReaderTest test([](QImageReader& reader) { return reader.size().width() > 100 ? throw std::bad_alloc() : decodePicture(reader); });
        CHECK(test.read(large).isNull());
        CHECK(test.marks().isEmpty());
        CHECK(test.read(small).size() == QSize(30, 30));
    }
    CHECK(availableMemory().value() > 100'000'000);
}

TEST_CASE("Crashing picture is tried once")
{
    const QTemporaryDir folder;
    const QStringList arguments{"--decode", folder.path(), "7", "8"};
    {
        OtherProgram first(thisProgram(), arguments);
        CHECK(first.wait() == -1);
        CHECK_FALSE(first.output().contains("shown"));
    }
    const auto everything = QDir(folder.path()).entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
    REQUIRE(everything.size() == 1);
    CHECK(everything.first().fileName() == u"decoding-7");
    CHECK(everything.first().size() == 0);
    CHECK((everything.first().permissions() & (QFile::ReadGroup | QFile::WriteGroup | QFile::ReadOther | QFile::WriteOther)) == 0);
    for (int start = 0; start < 2; ++start) {
        OtherProgram again(thisProgram(), arguments);
        CHECK(again.wait() == 0);
        CHECK(again.output() == "7 not shown\n8 shown\n");
    }

    // The window shows it like one that cannot be shown.
    WindowTest window;
    window.outside.markFolder = folder.path();
    prepare(window.file, [](HistoryStore& store) {
        for (int i = 1; i <= 8; ++i)
            REQUIRE(store.add(pictureCopy(pngOf({i, 5}), {i, 5})));
    });
    window.open();
    REQUIRE(window.list().at(1).id == 7);
    window.view()->setCurrentIndex(window.list().index(1));
    CHECK(eventually([&] { return window.child("pictureNote")->isVisible() && window.label("pictureNote").contains(u"нельзя показать"); }));
    window.view()->setCurrentIndex(window.list().index(0));
    CHECK(eventually([&] { return window.child<PictureView>("picture")->hasPicture() && !window.child("pictureNote")->isVisible(); }));
    CHECK(eventually([&] { return window.window->contents().pictureCount() >= 4; }));
    CHECK_FALSE(window.window->contents().picture(7));

    // A new history counts from the beginning again.
    PictureReader reader(folder.path());
    reader.forgetCrashes();
    CHECK(QDir(folder.path()).isEmpty());
    QImage image;
    reader.read({7, pngOf({5, 5}), {100, 100}, false}, &reader, [&](const QImage& read) { image = read; });
    CHECK(QTest::qWaitFor([&] { return image.size() == QSize(5, 5); }));
}

TEST_CASE("Folder for the marks of pictures")
{
    const QTemporaryDir folder;
    const auto shows = [](const QString& marks) {
        PictureReader reader(marks);
        QImage image;
        reader.read({7, pngOf({5, 5}), {100, 100}, false}, &reader, [&](const QImage& read) { image = read; });
        return QTest::qWaitFor([&] { return !image.isNull(); });
    };
    CHECK(shows("/nonexistent/clip"));
    CHECK(shows(folder.path() + "/new"));
    CHECK(QDir(folder.path() + "/new").exists());
    // Files of others there mean nothing and stay.
    const QStringList foreign{"decoding-", "decoding-7x", "decoding--7", "decoding-99999999999999999999", "recorder.sock", "paused"};
    for (const QString& name : foreign) {
        QFile file(folder.path() + "/new/" + name);
        REQUIRE(file.open(QIODevice::WriteOnly));
    }
    CHECK(shows(folder.path() + "/new"));
    CHECK(shows(folder.path() + "/new/paused")); // no folder at all
    PictureReader(folder.path() + "/new").forgetCrashes();
    CHECK(QDir(folder.path() + "/new").entryList(QDir::Files).size() == foreign.size());
    QFile::setPermissions(folder.path() + "/new", QFile::ReadOwner | QFile::ExeOwner);
    CHECK(shows(folder.path() + "/new"));
    QFile::setPermissions(folder.path() + "/new", QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
}

TEST_CASE("Cancelled picture is not delivered")
{
    ReaderTest test(endlessIfMarked);
    QObject other;
    bool wasDeliveredToOther = false;
    test.ask(1, pngOf(endlessSize));
    test.reader->read({1, pngOf({8, 8}), {100, 100}, false}, &other, [&](const QImage&) { wasDeliveredToOther = true; });
    test.ask(2, pngOf({8, 8}));
    test.ask(3, pngOf({8, 8}));
    REQUIRE(QTest::qWaitFor([&] { return test.marks() == QStringList("decoding-1"); }));
    test.reader->cancel(&test.context, 1); // while it is decoded; only for this one who asked
    test.reader->cancel(&test.context, 2); // while it waits
    REQUIRE(test.waitFor(1));
    CHECK(test.delivered.front().first == 3);
    CHECK(wasDeliveredToOther);

    // One that is ready, but whose answer has not arrived yet.
    test.delivered.clear();
    const int before = test.decodings;
    test.ask(4, pngOf({8, 8}));
    while (test.decodings == before || !test.marks().isEmpty())
        QThread::msleep(1);
    test.reader->cancelAll(&test.context);
    QTest::qWait(100);
    CHECK(test.delivered.empty());
    CHECK(test.marks().isEmpty());

    // Nobody is there any more.
    auto gone = std::make_unique<QObject>();
    test.reader->read({5, pngOf({8, 8}), {100, 100}, false}, gone.get(), [&](const QImage&) { FAIL("delivered"); });
    gone.reset();
    QTest::qWait(100);
}

TEST_CASE("Selected picture goes first")
{
    std::atomic<bool> isHeld = true;
    ReaderTest test([&](QImageReader& reader) { return reader.size() == endlessSize && isHeld ? endless(reader) : decodePicture(reader); });
    test.ask(1, pngOf(endlessSize));
    test.ask(2, pngOf({8, 8}));
    REQUIRE(QTest::qWaitFor([&] { return test.marks() == QStringList("decoding-1"); }));
    isHeld = false; // for its second time
    test.ask(3, pngOf({8, 8}), {100, 100}, true);
    REQUIRE(test.waitFor(3));
    QList<qint64> order;
    for (const auto& [entry, image] : test.delivered) {
        order << entry;
        CHECK_FALSE(image.isNull());
    }
    CHECK(order == QList<qint64>{3, 1, 2});
}

TEST_CASE("Decoding takes only so long")
{
    QElapsedTimer clock;
    clock.start();
    SECTION("in any format")
    {
        ReaderTest test(endless, availableMemory, 200);
        CHECK(test.read(pngOf({8, 8})).isNull());
        CHECK(clock.elapsed() < 2'000);
    }
    SECTION("in a small JPEG of many passes")
    {
        const QByteArray data = jpegOfManyPasses({4'000, 4'000}, 20'000);
        CHECK(data.size() < 10'000'000);
        ReaderTest test(decodePicture, availableMemory, 500);
        clock.start();
        CHECK(test.read(data).isNull());
        CHECK(clock.elapsed() < 3'000);
    }
}

TEST_CASE("Reader ends while it decodes")
{
    ReaderTest test(endless);
    test.ask(1, pngOf({8, 8}));
    test.ask(2, pngOf({8, 8}));
    REQUIRE(QTest::qWaitFor([&] { return !test.marks().isEmpty(); }));
    QElapsedTimer clock;
    clock.start();
    test.reader.reset();
    CHECK(clock.elapsed() < 1'000);
    CHECK(test.marks().isEmpty());
    QTest::qWait(50);
    CHECK(test.delivered.empty());
}
