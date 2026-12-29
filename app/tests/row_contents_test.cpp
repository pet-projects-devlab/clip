#include "row_contents.hpp"
#include "file_fixture.hpp"
#include "file_types.hpp"
#include "pictures.hpp"
#include "recording_window_fixture.hpp"

#include <QPainter>
#include <QScrollBar>

#include <mutex>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

// Where this colour is in a picture of the window, in its pixels.
QRect areaOf(const QImage& image, const QColor& colour, const QRect& within)
{
    QRect found;
    for (int y = within.top(); y <= within.bottom(); ++y) {
        for (int x = within.left(); x <= within.right(); ++x) {
            if (image.valid(x, y) && image.pixelColor(x, y) == colour)
                found |= QRect(x, y, 1, 1);
        }
    }
    return found;
}

QString details(const WindowTest& test, int row) { return test.list().index(row).data(EntryList::DetailsRole).toString(); }
QString state(const WindowTest& test, int row) { return test.list().index(row).data(EntryList::StateRole).toString(); }
bool hasPicture(const WindowTest& test, int row) { return test.window->contents().picture(test.list().at(row).id) != nullptr; }

// Notes which pictures are decoded, by their width, and lets one wait.
struct Decodings {
    std::mutex mutex;
    QList<int> widths;
    std::atomic<int> waitingWidth = 0;
    std::atomic<bool> isWaiting = false;

    Decode decode()
    {
        return [this](QImageReader& reader) {
            const int width = reader.size().width();
            {
                const std::scoped_lock lock(mutex);
                widths << width;
            }
            isWaiting = width == waitingWidth;
            while (width == waitingWidth)
                QThread::msleep(1);
            isWaiting = false;
            return decodePicture(reader);
        };
    }
    QList<int> all() { const std::scoped_lock lock(mutex); return widths; }
};

// Notes which files are looked up.
struct LookUps {
    std::mutex mutex;
    QList<QByteArray> paths;

    LookUp lookUp()
    {
        return [this](const QByteArray& path) {
            const std::scoped_lock lock(mutex);
            paths << path;
            return FileFacts{FileFacts::Found::Yes, false, 10, 1'000};
        };
    }
    QList<QByteArray> all() { const std::scoped_lock lock(mutex); return paths; }
};

const QList<std::pair<QSize, QColor>> shapes{{{1600, 1200}, QColor(200, 0, 0)}, {{1080, 2340}, QColor(0, 150, 0)},
                                             {{2400, 600}, QColor(0, 0, 200)}, {{20, 20}, QColor(150, 0, 150)}};

void checkShape(const QImage& image, const QRect& row, const Look& look, double scale, QSize size, const QColor& colour)
{
    const QSizeF box(look.px(74) * scale, look.px(50) * scale);
    const QSizeF expected = size.width() <= box.width() && size.height() <= box.height() ? QSizeF(size) : QSizeF(size).scaled(box, Qt::KeepAspectRatio);
    const QRect found = areaOf(image, colour, row);
    INFO(size.width() << " x " << size.height() << " at " << scale << ": " << found.width() << " x " << found.height());
    CHECK(std::abs(found.width() - expected.width()) <= 1.01);
    CHECK(std::abs(found.height() - expected.height()) <= 1.01);
    // In the middle of the place for the icon.
    const double left = row.left() + (look.px(6) + look.px(14)) * scale, width = look.px(76) * scale;
    CHECK(std::abs(found.center().x() - (left + width / 2)) <= 1.5);
    CHECK(std::abs(found.center().y() - row.center().y()) <= 1.5);
}

} // namespace

TEST_CASE("Thumbnails of visible pictures")
{
    WindowTest test;
    prepare(test.file, [](HistoryStore& store) {
        for (const auto& [size, colour] : shapes)
            REQUIRE(store.add(pictureCopy(pngOf(size, colour), size)));
    });
    const Look look(false, QApplication::font());
    SECTION("at 100 percent, in the window")
    {
        test.open();
        CHECK(test.list().rowCount() == 4); // before any thumbnail
        for (int row = 0; row < 4; ++row)
            REQUIRE(eventually([&] { return hasPicture(test, row); }));
        test.view()->setCurrentIndex({});
        const QImage image = test.view()->viewport()->grab().toImage();
        for (int row = 1; row < 4; ++row) { // the first one has the heading
            const auto& [size, colour] = shapes[3 - row];
            checkShape(image, test.view()->visualRect(test.list().index(row)), look, 1, size, colour);
        }
    }
    SECTION("at 200 percent")
    {
        HistoryService service(test.file.path());
        service.open(&service, {});
        const QTemporaryDir marks;
        PictureReader reader(marks.path());
        FileChecker checker;
        RowContents contents(service, reader, checker);
        EntryList list(Wording(Language::Russian), [] { return QDateTime::currentDateTime(); });
        list.setContents(contents);
        bool isThere = false;
        service.list({}, {}, &list, [&](const Result<ListPage>& page) { list.reset(valueOf(page)); isThere = true; });
        REQUIRE(eventually([&] { return isThere; }));
        QList<EntrySummary> entries;
        for (int row = 0; row < 4; ++row)
            entries << list.at(row);
        contents.show(entries, QSize(look.px(74), look.px(50)) * 2);
        const EntryDelegate delegate(look);
        for (int row = 1; row < 4; ++row) {
            REQUIRE(eventually([&] { return contents.picture(list.at(row).id) != nullptr; }));
            QStyleOptionViewItem option;
            option.rect = QRect(QPoint(0, 0), QSize(400, delegate.sizeHint(option, list.index(row)).height()));
            QImage image(option.rect.size() * 2, QImage::Format_RGB32);
            image.setDevicePixelRatio(2);
            image.fill(Qt::white);
            {
                QPainter painter(&image);
                delegate.paint(&painter, option, list.index(row));
            }
            const auto& [size, colour] = shapes[3 - row];
            checkShape(image, image.rect(), look, 2, size, colour);
        }
    }
}

TEST_CASE("Measures of spacious and compact rows")
{
    const Look look(false, QApplication::font());
    EntryDelegate delegate(look);
    CHECK(delegate.pictureSize() == QSizeF(look.px(76) - 2, look.px(52) - 2));
    delegate.setStyle({.density = Density::Compact});
    CHECK(delegate.pictureSize() == QSizeF(look.px(56) - 2, look.px(38) - 2));
    EntryList list(Wording(Language::Russian), [] { return QDateTime::currentDateTime(); }, EntryList::Order::Quick, 32);
    EntrySummary text, picture;
    text.id = 1;
    picture.id = 2;
    picture.type = EntryType::Image;
    list.reset({{}, {picture, text}, {}});
    CHECK(delegate.sizeHint({}, list.index(0)).height() == delegate.sizeHint({}, list.index(1)).height());
    if (look.px(15) == 15)
        CHECK(delegate.sizeHint({}, list.index(0)).height() == 44);
    // Without details lower, unless every row is to be as high as one of a picture.
    for (const Density density : {Density::Spacious, Density::Compact}) {
        delegate.setStyle({.density = density});
        const int picture = delegate.sizeHint({}, list.index(0)).height(), text = delegate.rowHeight();
        delegate.setStyle({.density = density, .hasDetails = false});
        CHECK(delegate.sizeHint({}, list.index(0)).height() == picture);
        CHECK(delegate.rowHeight() < text);
        for (const bool hasDetails : {true, false}) {
            delegate.setStyle({.density = density, .hasDetails = hasDetails, .isEven = true});
            CHECK(delegate.rowHeight() == picture);
            CHECK(delegate.sizeHint({}, list.index(1)).height() == picture);
        }
    }
    if (look.px(15) == 15) {
        delegate.setStyle({.hasDetails = false});
        CHECK(delegate.rowHeight() == 40);
        delegate.setStyle({.density = Density::Compact, .hasDetails = false});
        CHECK(delegate.rowHeight() == 30);
    }
}

TEST_CASE("Several files in one row")
{
    WindowTest test;
    const Files files;
    prepare(test.file, [&](HistoryStore& store) {
        QList<FileDetails> three{files.made("Смета.docx"), files.made("План.pdf"), files.made("Акт.pdf")};
        three[0].size = 1'000'000;
        three[1].size = 1'000'000;
        three[2].size = 100'000;
        REQUIRE(store.add(fileCopy(three)));
        REQUIRE(store.add(textCopy("newer")));
    });
    test.open();
    const EntrySummary& entry = test.list().at(1);
    CHECK(test.list().index(1).data(Qt::DisplayRole).toString() == u"3 файла: Смета.docx, План.pdf, Акт.pdf");
    CHECK(details(test, 1).endsWith(QString::fromUtf8(" · всего 2,1 МБ")));
    REQUIRE(eventually([&] { return test.window->contents().files(entry) != nullptr; }));
    const QImage image = test.view()->viewport()->grab().toImage();
    const QRect row = test.view()->visualRect(test.list().index(1));
    const QRect word = areaOf(image, typeOf("a.docx", false).band, row), pdf = areaOf(image, typeOf("a.pdf", false).band, row);
    REQUIRE_FALSE(word.isEmpty());
    REQUIRE_FALSE(pdf.isEmpty());
    CHECK(word.left() < pdf.left()); // the first at the left,
    CHECK(word.bottom() > pdf.bottom()); // lower
    CHECK(word.width() > pdf.width()); // and in front, so that it hides a part of the other
    CHECK(state(test, 1).isEmpty());
}

TEST_CASE("Missing files in the list")
{
    WindowTest test;
    const Files files;
    prepare(test.file, [&](HistoryStore& store) {
        const FileDetails one = files.made("one.txt"), folder{Files::uriOf(files.path("folder")), true, {}, {}};
        const QList<FileDetails> three{files.made("a.txt"), files.made("b.txt"), files.made("c.txt")};
        const FileDetails here = files.made("here.txt");
        for (const char* name : {"one.txt", "a.txt", "c.txt"})
            files.remove(name);
        REQUIRE(store.add(fileCopy({folder})));
        REQUIRE(store.add(fileCopy({here})));
        REQUIRE(store.add(fileCopy(three)));
        REQUIRE(store.add(fileCopy({one})));
    });
    test.open();
    REQUIRE(eventually([&] { return state(test, 0) == u"Файл не найден"; }));
    CHECK(eventually([&] { return state(test, 1) == u"Не найдено: 2 из 3"; }));
    CHECK(eventually([&] { return state(test, 3) == u"Папка не найдена"; }));
    CHECK(state(test, 2).isEmpty());
    const QString spoken = test.list().index(0).data(Qt::AccessibleTextRole).toString();
    CHECK(spoken.contains(u"Файл не найден"));
    CHECK(spoken.contains(u"текст, 10 Б"));
    // Said in words, in the colour of warnings.
    const QImage image = test.view()->viewport()->grab().toImage();
    CHECK_FALSE(areaOf(image, coloursOf(false).later, test.view()->visualRect(test.list().index(0))).isEmpty());
    CHECK(areaOf(image, coloursOf(false).later, test.view()->visualRect(test.list().index(2))).isEmpty());
    // Its title steps back.
    CHECK(areaOf(image, coloursOf(false).ink, test.view()->visualRect(test.list().index(0))).isEmpty());
    CHECK_FALSE(areaOf(image, coloursOf(false).ink, test.view()->visualRect(test.list().index(2))).isEmpty());
}

TEST_CASE("State is checked again")
{
    WindowTest test;
    const Files files;
    prepare(test.file, [&](HistoryStore& store) {
        REQUIRE(store.add(fileCopy({files.made("a.txt")})));
        REQUIRE(store.add(textCopy("newer")));
    });
    SECTION("when the window gets the focus")
    {
        test.open();
        REQUIRE(eventually([&] { const RowFiles* now = test.window->contents().files(test.list().at(1)); return now && now->now[0].state == FileState::Unchanged; }));
        QWidget other;
        other.show();
        other.activateWindow();
        REQUIRE(QTest::qWaitForWindowActive(&other));
        files.remove("a.txt");
        QTest::qWait(300);
        CHECK(state(test, 1).isEmpty());
        test.window->activateWindow();
        CHECK(eventually([&] { return state(test, 1) == u"Файл не найден"; }, 1'000));
    }
    SECTION("when it comes into view and is old")
    {
        test.outside.staleMs = 200;
        test.open();
        REQUIRE(eventually([&] { const RowFiles* now = test.window->contents().files(test.list().at(1)); return now && now->now[0].state == FileState::Unchanged; }));
        files.remove("a.txt");
        QTest::qWait(300);
        test.window->resize(test.window->width(), test.window->height() - 20); // the view lays its rows out again
        CHECK(eventually([&] { return state(test, 1) == u"Файл не найден"; }, 1'000));
    }
}

TEST_CASE("Network files wait for the selection")
{
    LookUps lookUps;
    WindowTest test;
    test.outside.lookUp = lookUps.lookUp();
    test.outside.drives = [] { return QList<Drive>{{"/", false}, {"/far", true}}; };
    prepare(test.file, [](HistoryStore& store) {
        REQUIRE(store.add(fileCopy({{"smb://server/c.txt", false, 10, 1'000}})));
        REQUIRE(store.add(fileCopy({{"file:///far/b.txt", false, 10, 1'000}})));
        REQUIRE(store.add(fileCopy({{"file:///near/a.txt", false, 10, 1'000}})));
        REQUIRE(store.add(textCopy("newer")));
    });
    test.open();
    REQUIRE(eventually([&] { return !lookUps.all().isEmpty(); }));
    QTest::qWait(500);
    CHECK(lookUps.all() == QList<QByteArray>{"/near/a.txt"});
    test.select("b.txt");
    CHECK(eventually([&] { return lookUps.all().contains("/far/b.txt"); }));
    test.select("c.txt");
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    QTest::qWait(300);
    for (const QByteArray& path : lookUps.all())
        CHECK((path == "/near/a.txt" || path == "/far/b.txt"));
}

TEST_CASE("Rows scrolled past are not decoded")
{
    Decodings decodings;
    WindowTest test;
    test.outside.decode = decodings.decode();
    prepare(test.file, [](HistoryStore& store) {
        for (int i = 0; i < 1'000; ++i)
            REQUIRE(store.add(pictureCopy(pngOf({100 + i, 10}), {100 + i, 10})));
    });
    test.open();
    QScrollBar* bar = test.view()->verticalScrollBar();
    while (test.list().next() || bar->value() < bar->maximum()) {
        bar->setValue(bar->value() + 400);
        QTest::qWait(2);
    }
    const auto before = decodings.all().size(); // of the rows seen at the start
    const int first = test.view()->indexAt({100, 0}).row();
    REQUIRE(first > 900);
    for (int row = first; row < 1'000; ++row)
        REQUIRE(eventually([&] { return hasPicture(test, row); }));
    const QList<int> all = decodings.all();
    CHECK(all.size() < 100);
    CHECK(all.value(before) == test.list().at(first).imageSize->width()); // from top to bottom
}

TEST_CASE("Deleted entry gets no late picture")
{
    Decodings decodings;
    WindowTest test;
    decodings.waitingWidth = 200;
    test.outside.decode = decodings.decode();
    prepare(test.file, [](HistoryStore& store) {
        REQUIRE(store.add(pictureCopy(pngOf({100, 10}), {100, 10})));
        REQUIRE(store.add(pictureCopy(pngOf({200, 10}), {200, 10})));
    });
    test.open();
    REQUIRE(eventually([&] { return decodings.isWaiting.load(); }));
    const qint64 id = test.list().at(0).id;
    test.view()->setFocus();
    test.press(Qt::Key_Delete);
    decodings.waitingWidth = 0;
    REQUIRE(eventually([&] { return hasPicture(test, 0); })); // the other one
    CHECK(test.window->contents().picture(id) == nullptr);
    CHECK(test.window->contents().pictureCount() == 1);
    test.press(Qt::Key_Z, Qt::ControlModifier);
    CHECK(eventually([&] { return test.window->contents().picture(id) != nullptr; }));
}

TEST_CASE("Memory for thumbnails is limited")
{
    const HistoryFile file;
    prepare(file, [](HistoryStore& store) {
        for (int i = 0; i < 6; ++i)
            REQUIRE(store.add(pictureCopy(pngOf({100 + i, 100}), {100 + i, 100})));
    });
    HistoryService service(file.path());
    service.open(&service, {});
    QList<EntrySummary> entries;
    service.list({}, {}, &service, [&](const Result<ListPage>& page) { entries = valueOf(page).others; });
    REQUIRE(eventually([&] { return entries.size() == 6; }));
    const QTemporaryDir marks;
    PictureReader reader(marks.path());
    FileChecker checker;
    RowContents contents(service, reader, checker, 30'000, 3 * 50 * 50 * 4);
    const auto show = [&](qsizetype from, qsizetype count, QSize box = {50, 50}) {
        const QList<EntrySummary> rows = entries.sliced(from, count);
        contents.show(rows, box);
        REQUIRE(eventually([&] {
            return std::ranges::all_of(rows, [&](const EntrySummary& entry) {
                const QPixmap* picture = contents.picture(entry.id);
                return picture && std::max(picture->width(), picture->height()) == box.width();
            });
        }));
    };
    show(0, 2);
    show(2, 2);
    CHECK(contents.pictureCount() == 3);
    CHECK(contents.picture(entries[1].id)); // used later than the first
    CHECK_FALSE(contents.picture(entries[0].id));
    show(0, 5); // never one that is in view
    CHECK(contents.pictureCount() == 5);
    show(0, 1, {100, 100}); // another scaling of the screen
    contents.clear();
    CHECK(contents.pictureCount() == 0);
}

TEST_CASE("Recorded picture gets its thumbnail")
{
    RecordingWindow test;
    prepare(test.file, [](HistoryStore& store) {
        for (int i = 0; i < 30; ++i)
            REQUIRE(store.add(textCopy(QString::number(i), 1'000)));
    });
    test.open();
    test.connectRecorder();
    test.copy(pictureCopy(pngOf({300, 200}), {300, 200}, "image/png", QDateTime::currentMSecsSinceEpoch()));
    REQUIRE(eventually([&] { return test.list().at(0).type == EntryType::Image; }));
    CHECK(eventually([&] { return hasPicture(test, 0); }));

    // The same file, copied again after a change: what is known about it is new too.
    const Files files;
    test.copy(fileCopy({files.made("a.txt")}, QDateTime::currentMSecsSinceEpoch()));
    REQUIRE(eventually([&] { return test.list().at(0).title == u"a.txt"; }));
    const auto known = [&] { const RowFiles* now = test.window->contents().files(test.list().at(0)); return now ? now->files[0].size.value_or(-1) : -1; };
    CHECK(eventually([&] { return known() == 10; }));
    test.copy(fileCopy({files.made("a.txt", "longer than before")}, QDateTime::currentMSecsSinceEpoch()));
    CHECK(eventually([&] { return known() == 18; }));
}

TEST_CASE("Closed window looks up no files")
{
    LookUps lookUps;
    WindowTest test;
    test.outside.lookUp = lookUps.lookUp();
    test.timings.previewDelayMs = 0;
    prepare(test.file, [&](HistoryStore& store) {
        REQUIRE(store.add(fileCopy({FileDetails{"file:///data/a.txt", false, 10, 1'000}})));
        REQUIRE(store.add(textCopy("newer")));
    });
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate() && lookUps.all().size() == 1; }));
    test.view()->setCurrentIndex(test.list().index(1));
    QCoreApplication::processEvents(); // the entry is asked for
    QThread::msleep(100);              // and its answer waits for the window
    const auto before = lookUps.all().size();
    test.window->close();
    QTest::qWait(300);
    CHECK(lookUps.all().size() == before);
    CHECK(test.window->contents().files(test.list().at(1)) == nullptr);
}

TEST_CASE("Interrupted check of a row is made again")
{
    std::atomic<bool> isHeld = true;
    WindowTest test;
    test.outside.lookUp = [&](const QByteArray&) {
        while (isHeld)
            QThread::msleep(1);
        return FileFacts{FileFacts::Found::No};
    };
    prepare(test.file, [&](HistoryStore& store) {
        for (int i = 0; i < 100; ++i)
            REQUIRE(store.add(textCopy(QString("text %1").arg(i))));
        REQUIRE(store.add(fileCopy({FileDetails{"file:///data/a.txt", false, 10, 1'000}})));
        REQUIRE(store.add(textCopy("newest")));
    });
    test.open();
    REQUIRE(eventually([&] { return test.window->contents().files(test.list().at(1)) != nullptr; }));
    auto* bar = test.view()->verticalScrollBar();
    bar->setValue(bar->maximum());
    QTest::qWait(200);
    isHeld = false;
    QTest::qWait(200);
    bar->setValue(0);
    CHECK(eventually([&] { return state(test, 1) == u"Файл не найден"; }, 1'000));
}

namespace {

// The rows of a history, drawn without a window.
class DrawnRows {
public:
    explicit DrawnRows(const HistoryFile& file) : m_service(file.path()), m_reader(m_marks.path()), m_contents(m_service, m_reader, m_checker)
    {
        openService(m_service);
        list.setContents(m_contents);
        bool isThere = false;
        m_service.list({}, {}, &list, [&](const Result<ListPage>& page) { list.reset(valueOf(page)); isThere = true; });
        REQUIRE(eventually([&] { return isThere; }));
        for (int row = 0; row < list.rowCount(); ++row)
            m_entries << list.at(row);
    }
    // Waits for the thumbnails and the files.
    void read(const EntryDelegate& delegate, double scale)
    {
        const QSize box = (delegate.pictureSize() * scale).toSize();
        m_contents.show(m_entries, box);
        REQUIRE(eventually([&] {
            return std::ranges::all_of(m_entries, [&](const EntrySummary& entry) {
                if (entry.type == EntryType::Image) {
                    const QPixmap* picture = m_contents.picture(entry.id);
                    return picture && picture->size() == expected(*entry.imageSize, box);
                }
                const RowFiles* files = m_contents.files(entry);
                return entry.type != EntryType::Files || (files && files->count(FileState::Unknown) == 0);
            });
        }));
    }
    static QSize expected(QSize picture, QSize box)
    {
        return picture.width() <= box.width() && picture.height() <= box.height() ? picture : picture.toSizeF().scaled(box, Qt::KeepAspectRatio).toSize();
    }
    int height(const EntryDelegate& delegate, int row) const { return delegate.sizeHint({}, list.index(row)).height(); }
    bool hasHeading(int row) const { return !list.index(row).data(EntryList::HeadingRole).toString().isEmpty(); }
    QImage draw(const EntryDelegate& delegate, int row, double scale) const
    {
        QStyleOptionViewItem option;
        option.rect = QRect(0, 0, width, height(delegate, row));
        QImage image((QSizeF(option.rect.size()) * scale).toSize(), QImage::Format_RGB32);
        image.setDevicePixelRatio(scale);
        image.fill(Qt::white);
        QPainter painter(&image);
        delegate.paint(&painter, option, list.index(row));
        return image;
    }

    static constexpr int width = 500;
    EntryList list{Wording(Language::Russian), [] { return QDateTime::currentDateTime(); }};

private:
    const QTemporaryDir m_marks;
    HistoryService m_service;
    PictureReader m_reader;
    FileChecker m_checker;
    RowContents m_contents;
    QList<EntrySummary> m_entries;
};

// What is drawn on white.
QRect drawnIn(const QImage& image, const QRect& within)
{
    QRect found;
    for (int y = within.top(); y <= within.bottom(); ++y) {
        for (int x = within.left(); x <= within.right(); ++x) {
            if (image.valid(x, y) && image.pixel(x, y) != qRgb(255, 255, 255))
                found |= QRect(x, y, 1, 1);
        }
    }
    return found;
}

} // namespace

TEST_CASE("Rows in both densities")
{
    const Files files;
    const HistoryFile file;
    prepare(file, [&](HistoryStore& store) {
        const FileDetails here = files.made("here.txt"), gone = files.made("gone.txt");
        REQUIRE(store.add(fileCopy({here, gone, files.made("more.txt")})));
        REQUIRE(store.add(fileCopy({gone})));
        REQUIRE(store.add(fileCopy({here})));
        files.remove("gone.txt");
        for (const auto& [size, colour] : shapes)
            REQUIRE(store.add(pictureCopy(pngOf(size, colour), size)));
        REQUIRE(store.add(textCopy("https://example.com/page")));
        REQUIRE(store.add(textCopy("Просто текст")));
        REQUIRE(store.add(textCopy("Самый новый"))); // below the heading
        for (const char* pinned : {"Щётка", "Ещё одна"})
            REQUIRE(store.setPinned(valueOf(store.add(textCopy(pinned))), true));
    });
    DrawnRows rows(file);
    const Look look(false, QApplication::font());
    const Colours& colours = look.colours();
    REQUIRE(rows.list.rowCount() == 12);
    for (const bool hasDetails : {true, false}) {
        rows.list.setHasDetails(hasDetails);
        EntryDelegate spacious(look), compact(look);
        spacious.setStyle({.density = Density::Spacious, .hasDetails = hasDetails});
        compact.setStyle({.density = Density::Compact, .hasDetails = hasDetails});
        for (int row = 0; row < rows.list.rowCount(); ++row) {
            CAPTURE(hasDetails, row);
            CHECK(rows.height(compact, row) < rows.height(spacious, row));
        }
        for (const EntryDelegate* delegate : {&spacious, &compact}) {
            const bool isCompact = delegate == &compact;
            for (const double scale : {1.0, 2.0}) {
                rows.read(*delegate, scale);
                const QSize box = (delegate->pictureSize() * scale).toSize();
                const double symbolLeft = (look.px(6) + look.px(14)) * scale, symbolRight = symbolLeft + look.px(isCompact ? 56 : 76) * scale,
                             textLeft = symbolRight + look.px(12) * scale;
                int drawn = 0;
                for (int row = 0; row < rows.list.rowCount(); ++row) {
                    if (rows.hasHeading(row))
                        continue;
                    ++drawn;
                    const QImage image = rows.draw(*delegate, row, scale);
                    const EntrySummary& entry = rows.list.at(row);
                    INFO((isCompact ? "compact" : "spacious") << ", details " << hasDetails << ", scale " << scale << ": "
                                                              << rows.list.index(row).data().toString().toStdString());
                    // The symbol stays in its place, and every title begins at the same one.
                    const QRect symbol = drawnIn(image, QRect(0, 0, qRound(textLeft - scale), image.height()));
                    REQUIRE_FALSE(symbol.isEmpty());
                    CHECK(symbol.left() >= symbolLeft);
                    CHECK(symbol.right() < symbolRight);
                    const QRect texts = drawnIn(image, QRect(qRound(textLeft - scale), 0, qRound((DrawnRows::width - 60) * scale - textLeft), image.height()));
                    CHECK(texts.left() >= textLeft - scale);
                    CHECK(texts.left() <= textLeft + 3 * scale);
                    CHECK(texts.top() > 0);
                    CHECK(texts.bottom() < image.height() - 1);
                    // Two lines, one below the other, or a title in the middle.
                    const QRect title = areaOf(image, colours.ink, texts), below = areaOf(image, colours.mute, texts);
                    const bool isGone = !rows.list.index(row).data(EntryList::StateRole).toString().isEmpty();
                    if (!isGone) {
                        CHECK_FALSE(title.isEmpty());
                        CHECK(below.isEmpty() == !hasDetails);
                        if (hasDetails)
                            CHECK(title.bottom() < below.top());
                        else
                            CHECK(std::abs(texts.center().y() - image.height() / 2.0) <= 4 * scale);
                    }
                    if (entry.type != EntryType::Image)
                        continue;
                    // Whole, in its proportions, and one of its pixels for one of the screen.
                    const auto shape = std::ranges::find(shapes, *entry.imageSize, &std::pair<QSize, QColor>::first);
                    REQUIRE(shape != shapes.end());
                    const QRect picture = areaOf(image, shape->second, image.rect());
                    const QSize expected = DrawnRows::expected(shape->first, box);
                    CHECK(std::abs(picture.width() - expected.width()) <= 1);
                    CHECK(std::abs(picture.height() - expected.height()) <= 1);
                }
                CHECK(drawn == 10);
            }
        }
    }
}

TEST_CASE("Rows without program and time")
{
    const Files files;
    const HistoryFile file;
    const Program program{"mail", "Mail <b>&\tnews"};
    prepare(file, [&](HistoryStore& store) {
        const auto add = [&](NewEntry copy) {
            copy.program = program;
            return valueOf(store.add(copy));
        };
        const FileDetails here = files.made("here.txt"), one = files.made("one.txt");
        const QList<FileDetails> three{files.made("a.txt"), files.made("b.txt"), files.made("c.txt")};
        for (const char* name : {"a.txt", "c.txt"})
            files.remove(name);
        add(fileCopy(three));
        add(fileCopy({one}));
        add(fileCopy({here}));
        add(textCopy("Просто текст"));
        REQUIRE(store.setPinned(add(textCopy("Закреплён")), true));
    });
    DrawnRows rows(file);
    const Look look(false, QApplication::font());
    const Colours& colours = look.colours();
    EntryDelegate delegate(look);
    CHECK(rows.list.index(1).data(Qt::ToolTipRole).toString().isEmpty()); // everything can be seen
    rows.list.setHasDetails(false);
    delegate.setStyle({.hasDetails = false});
    const auto heights = [&] {
        QList<int> all;
        for (int row = 0; row < rows.list.rowCount(); ++row)
            all << rows.height(delegate, row);
        return all;
    };
    const QList<int> before = heights();
    files.remove("one.txt");
    rows.read(delegate, 1);
    CHECK(heights() == before); // whatever becomes known of the files
    REQUIRE(rows.list.rowCount() == 5);
    const QString states[] = {{}, {}, {}, "Файл не найден", "Не найдено: 2 из 3"};
    for (int row = 0; row < 5; ++row) {
        CAPTURE(row);
        const QImage image = rows.draw(delegate, row, 1);
        const QRect below(100, rows.hasHeading(row) ? image.height() - delegate.rowHeight() : 0, 300, image.height());
        CHECK(rows.list.index(row).data(EntryList::StateRole).toString() == states[row]);
        CHECK(areaOf(image, colours.later, below).isEmpty() == states[row].isEmpty());
        if (row < 3)
            CHECK(areaOf(image, colours.mute, below).isEmpty());
        const QString toolTip = rows.list.index(row).data(Qt::ToolTipRole).toString();
        const QString time = rows.list.details(row).time;
        CHECK_FALSE(time.isEmpty());
        CHECK(toolTip.contains(time));
        CHECK(toolTip.contains(u"Mail &lt;b&gt;&amp;"));
        CHECK_FALSE(toolTip.contains(u"<b>"));
        CHECK(rows.list.index(row).data(Qt::AccessibleTextRole).toString().contains(time));
    }
}
