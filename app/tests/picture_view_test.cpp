#include "picture_view.hpp"
#include "file_fixture.hpp"
#include "helpers.hpp"
#include "pictures.hpp"
#include "window_fixture.hpp"

#include <QDialogButtonBox>
#include <QDirIterator>
#include <QFileDialog>
#include <QLineEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>

#include <atomic>
#include <cerrno>
#include <semaphore>
#include <unistd.h>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

PictureView* large(const WindowTest& test) { return test.child<PictureView>("picture"); }

void showPicture(WindowTest& test, int row)
{
    test.view()->setCurrentIndex(test.list().index(row));
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate() && large(test)->hasPicture(); }));
}

QImage shot(const WindowTest& test) { return large(test)->grab().toImage(); }

// Every file below the folders in which Clip could leave something. The system keeps its list of fonts there too.
QSet<QString> everyFile(const QString& except)
{
    QSet<QString> files;
    for (const QString& folder : {QDir::homePath(), runtimeFolder(), QDir::tempPath()}) {
        QDirIterator each(folder, QDir::Files | QDir::Hidden | QDir::System, QDirIterator::Subdirectories);
        while (each.hasNext()) {
            if (const QString file = each.next(); !file.startsWith(except) && !file.contains(u"/fontconfig/"))
                files << file;
        }
    }
    return files;
}

const qint64 thatAfternoon = QDateTime(QDate(2026, 12, 27), QTime(14, 32)).toMSecsSinceEpoch();

// Answers the dialog for saving with this path; empty stands for "Cancel".
struct Chooser {
    QString answer;
    QStringList suggested;
    QStringList suffixes;
    ChooseFile choose()
    {
        return [this](QWidget*, const QString& path, const QString& suffix, const std::function<void(const QString&)>& done) {
            suggested << path;
            suffixes << suffix;
            if (!answer.isEmpty())
                done(answer);
        };
    }
};

} // namespace

TEST_CASE("Picture is fitted")
{
    // In units of the desktop, on screens of 100 and of 200 percent.
    const QRectF area(10, 10, 400, 300);
    CHECK(fitted({1600, 1200}, area, 1).size() == QSizeF(400, 300));
    CHECK(fitted({1600, 400}, area, 2).size() == QSizeF(400, 100));
    CHECK(fitted({40, 30}, area, 1) == QRectF(190, 145, 40, 30));
    CHECK(fitted({40, 30}, area, 2) == QRectF(200, 152.5, 20, 15));
    CHECK(fitted({1, 60'000}, area, 1).width() >= 1);

    WindowTest test;
    const std::pair<QSize, QColor> pictures[] = {{{1600, 1200}, QColor(200, 0, 0)}, {{1080, 20'000}, QColor(0, 150, 0)}, {{40, 30}, QColor(0, 0, 200)}};
    prepare(test.file, [&](HistoryStore& store) {
        for (const auto& [size, colour] : pictures)
            REQUIRE(store.add(pictureCopy(pngOf(size, colour), size)));
    });
    test.open();
    for (const QSize window : {test.window->minimumSize(), QSize(1'200, 900), QSize(1'000, 600)}) {
        test.window->resize(window);
        for (int row = 0; row < 3; ++row) {
            showPicture(test, row);
            QTest::qWait(30);
            const auto& [size, colour] = pictures[2 - row];
            const QImage image = shot(test);
            QRect found;
            for (int y = 0; y < image.height(); ++y) {
                for (int x = 0; x < image.width(); ++x) {
                    if (image.pixelColor(x, y) == colour)
                        found |= QRect(x, y, 1, 1);
                }
            }
            INFO(window.width() << " wide, picture " << size.width() << ": " << found.width() << " x " << found.height() << " in " << image.width() << " x "
                                << image.height());
            if (size.width() == 40) {
                CHECK(found.size() == size);
                continue;
            }
            // Wholly inside, as large as the frame allows, and in proportion.
            CHECK(image.rect().adjusted(5, 5, -5, -5).contains(found));
            CHECK((found.width() >= image.width() - 85 || found.height() >= image.height() - 85));
            const double other = found.height() * double(size.width()) / size.height();
            CHECK(std::abs(found.width() - other) <= 1.5);
        }
    }
}

TEST_CASE("Transparent picture is readable in both themes")
{
    QImage letters = filled({200, 100}, Qt::transparent, QImage::Format_ARGB32);
    for (int x = 90; x < 110; ++x) {
        for (int y = 20; y < 80; ++y)
            letters.setPixelColor(x, y, Qt::black);
    }
    WindowTest test;
    prepare(test.file, [&](HistoryStore& store) { REQUIRE(store.add(pictureCopy(encoded(letters, "png"), {200, 100}))); });
    test.open();
    showPicture(test, 0);
    const auto ground = [&] {
        QTest::qWait(30);
        const QRect area = large(test)->pictureArea().toAlignedRect().adjusted(5, 5, -5, -5); // without the round corners
        return shot(test).copy(area);
    };
    const QImage light = ground();
    test.scheme.set(Qt::ColorScheme::Dark);
    REQUIRE(eventually([&] { return large(test)->hasPicture(); }));
    CHECK(ground() == light);
    QSet<QRgb> colours;
    for (int y = 0; y < light.height(); ++y) {
        for (int x = 0; x < light.width(); ++x)
            colours << light.pixel(x, y);
    }
    CHECK(colours == QSet<QRgb>{0xff000000, 0xffffffff, 0xffe6ebe9});
}

TEST_CASE("Deleted picture is dropped")
{
    std::binary_semaphore goOn(0);
    std::atomic<bool> isHeld = false, isDecoding = false;
    WindowTest test;
    test.outside.decode = [&](QImageReader& reader) {
        if (isHeld && reader.size().width() == 300) {
            isDecoding = true;
            goOn.acquire();
        }
        return decodePicture(reader);
    };
    prepare(test.file, [](HistoryStore& store) {
        REQUIRE(store.add(textCopy("text")));
        REQUIRE(store.add(pictureCopy(pngOf({300, 200}), {300, 200})));
    });
    test.open();
    showPicture(test, 0);
    test.view()->setFocus();
    SECTION("while it is shown")
    {
        test.press(Qt::Key_Delete);
        CHECK_FALSE(large(test)->hasPicture()); // at once, not with the next preview
        CHECK(test.window->contents().pictureCount() == 0);
    }
    SECTION("while it is being decoded")
    {
        test.window->close();
        isHeld = true;
        test.window->showFresh();
        REQUIRE(QTest::qWaitForWindowActive(test.window.get()));
        REQUIRE(eventually([&] { return isDecoding.load(); }));
        CHECK_FALSE(large(test)->hasPicture());
        test.view()->setFocus();
        test.press(Qt::Key_Delete);
        isHeld = false;
        goOn.release();
        QTest::qWait(200);
        CHECK_FALSE(large(test)->hasPicture());
        CHECK(test.window->contents().pictureCount() == 0);
    }
    REQUIRE(eventually([&] { return test.child("undoOffer")->isVisible(); }));
    test.press(Qt::Key_Z, Qt::ControlModifier);
    CHECK(eventually([&] { return large(test)->hasPicture() && test.window->contents().pictureCount() == 1; }));
}

TEST_CASE("Picture is saved unchanged")
{
    const QTemporaryDir folder;
    Chooser chooser;
    WindowTest test;
    test.outside.chooseFile = chooser.choose();
    const QByteArray png = pngOf({30, 20});
    prepare(test.file, [&](HistoryStore& store) {
        REQUIRE(store.add(pictureCopy(webp(), {17, 1}, "image/webp", thatAfternoon)));
        REQUIRE(store.add(pictureCopy(png, {30, 20}, "image/png", thatAfternoon)));
    });
    test.open();
    const std::pair<QString, QByteArray> expected[] = {{"Картинка 2026-12-27 14-32.png", png}, {"Картинка 2026-12-27 14-32.webp", webp()}};
    for (int row = 0; row < 2; ++row) {
        const auto& [name, data] = expected[row];
        test.view()->setCurrentIndex(test.list().index(row));
        REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
        chooser.answer = folder.path() + '/' + name;
        test.click("savePicture");
        REQUIRE(eventually([&] { return test.child("saved")->isVisible() && test.label("saved") == "Картинка сохранена: " + name; }));
        CHECK(QFileInfo(chooser.suggested.last()).fileName() == name);
        CHECK(chooser.suffixes.last() == QFileInfo(name).suffix());
        CHECK(clip::test::bytesOf(chooser.answer) == data);
    }
    CHECK(QFileInfo(chooser.suggested[0]).path() == QStandardPaths::writableLocation(QStandardPaths::PicturesLocation));
    CHECK(QFileInfo(chooser.suggested[1]).path() == folder.path()); // where the last one went
    CHECK(QDir(folder.path()).entryList(QDir::Files | QDir::Hidden).size() == 2);
}

TEST_CASE("Failed saving is reported")
{
    REQUIRE(::geteuid() != 0); // root may write everywhere
    const Files files;
    files.write("closed/old.png", "old");
    files.write("full/old.png", "old");
    Chooser chooser;
    std::atomic<int> writeError = 0;
    WindowTest test;
    test.outside.chooseFile = chooser.choose();
    test.outside.write = [&](int file, const void* data, std::size_t size) -> ssize_t {
        if (const int error = writeError; error > 0) {
            writeError = -error;
            return ::write(file, data, std::min<std::size_t>(size, 10)); // the beginning still fits
        } else if (error < 0) {
            errno = -error;
            return -1;
        }
        return ::write(file, data, size);
    };
    prepare(test.file, [](HistoryStore& store) { REQUIRE(store.add(pictureCopy(pngOf({30, 20}), {30, 20}))); });
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    const auto fails = [&](const QString& folder, const QString& reason) {
        chooser.answer = files.path(folder + "/old.png");
        test.click("savePicture");
        CHECK(eventually([&] { return test.child("changeFailed")->isVisible() && test.label("changeFailed") == "Не удалось сохранить картинку: " + reason; }));
        CHECK(clip::test::bytesOf(chooser.answer) == "old");
        CHECK(QDir(files.path(folder)).entryList(QDir::Files | QDir::Hidden) == QStringList{"old.png"});
    };
    QFile::setPermissions(files.path("closed"), QFile::ReadOwner | QFile::ExeOwner);
    fails("closed", "нет доступа");
    QFile::setPermissions(files.path("closed"), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    writeError = ENOSPC;
    fails("full", "на диске нет места");
    writeError = EIO;
    fails("full", "ошибка записи");
    writeError = 0;
    chooser.answer = files.path("missing/new.png");
    test.click("savePicture");
    CHECK(eventually([&] { return test.label("changeFailed").endsWith("ошибка записи") && !QFileInfo::exists(files.path("missing")); }));
}

TEST_CASE("Program ends while a picture is saved")
{
    const Files files;
    files.write("old.png", "old");
    Chooser chooser;
    chooser.answer = files.path("old.png");
    std::atomic<bool> isWriting = false;
    const QByteArray png = pngOf({30, 20});
    {
        WindowTest test;
        test.outside.chooseFile = chooser.choose();
        test.outside.write = [&](int file, const void* data, std::size_t size) {
            isWriting = true;
            QThread::msleep(300);
            return ::write(file, data, size);
        };
        prepare(test.file, [&](HistoryStore& store) { REQUIRE(store.add(pictureCopy(png, {30, 20}))); });
        test.open();
        REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
        test.click("savePicture");
        REQUIRE(eventually([&] { return isWriting.load(); }));
    }
    CHECK(clip::test::bytesOf(chooser.answer) == png);
}

TEST_CASE("Thumbnails leave nothing behind")
{
    // Other tests beside this one use the common folder for temporary files.
    const QTemporaryDir own;
    const auto restore = qScopeGuard([before = qEnvironmentVariableIsSet("TMPDIR") ? std::optional(qgetenv("TMPDIR")) : std::nullopt] {
        before ? qputenv("TMPDIR", *before) : qunsetenv("TMPDIR");
    });
    qputenv("TMPDIR", own.path().toUtf8());
    REQUIRE(QDir::tempPath() == own.path());
    WindowTest test;
    prepare(test.file, [](HistoryStore& store) {
        for (int i = 0; i < 4; ++i)
            REQUIRE(store.add(pictureCopy(pngOf({300 + i, 200}), {300 + i, 200})));
    });
    const QSet<QString> before = everyFile(test.file.folder());
    test.open();
    showPicture(test, 0);
    REQUIRE(eventually([&] { return test.window->contents().pictureCount() == 4; }));
    test.view()->setFocus();
    test.press(Qt::Key_Delete);
    CHECK(test.window->contents().pictureCount() == 3); // at once
    CHECK_FALSE(large(test)->hasPicture());
    REQUIRE(eventually([&] { return large(test)->hasPicture(); })); // the next one
    test.window->close();
    CHECK(test.window->contents().pictureCount() == 0);
    CHECK_FALSE(large(test)->hasPicture());
    QTest::qWait(300);
    CHECK(test.window->contents().pictureCount() == 0);
    CHECK_FALSE(large(test)->hasPicture());
    CHECK((everyFile(test.file.folder()) - before).values() == QStringList());
    test.window->showFresh();
    CHECK(eventually([&] { return large(test)->hasPicture() && test.window->contents().pictureCount() == 3; }));
}

TEST_CASE("Large picture is decoded once")
{
    std::atomic<int> decodings = 0;
    WindowTest test;
    test.outside.decode = [&](QImageReader& reader) {
        decodings += reader.scaledSize().width() == 300 || reader.size() == QSize(300, 200);
        return decodePicture(reader);
    };
    prepare(test.file, [](HistoryStore& store) { REQUIRE(store.add(pictureCopy(pngOf({300, 200}), {300, 200}))); });
    test.open();
    showPicture(test, 0);
    REQUIRE(eventually([&] { return test.window->contents().pictureCount() == 1; }));
    const int before = decodings; // for the row and for the preview
    CHECK(before == 2);
    test.window->resize(900, 600);
    test.scheme.set(Qt::ColorScheme::Dark);
    QTest::qWait(200);
    CHECK(large(test)->hasPicture());
    CHECK(decodings == before);
}

TEST_CASE("New history drops the pictures of the damaged one")
{
    WindowTest test;
    prepare(test.file, [](HistoryStore& store) { REQUIRE(store.add(pictureCopy(pngOf({300, 200}), {300, 200}))); });
    const QTemporaryDir marks;
    test.outside.markFolder = marks.path();
    QFile mark(marks.path() + "/decoding-99");
    REQUIRE(mark.open(QIODevice::WriteOnly));
    test.open();
    showPicture(test, 0);
    REQUIRE(eventually([&] { return test.window->contents().pictureCount() == 1; })); // nothing else is asked for
    test.service->failNext(StoreError::Damaged);
    test.type("x");
    REQUIRE(eventually([&] { return test.child("damageFound")->isVisible(); }));
    test.click("damageFoundButton");
    REQUIRE(eventually([&] { return test.child("setAside")->isVisible(); }));
    CHECK(test.window->contents().pictureCount() == 0);
    CHECK_FALSE(large(test)->hasPicture());
    CHECK(QDir(marks.path()).isEmpty());
}

TEST_CASE("Qt's own dialog saves the picture")
{
    const QTemporaryDir folder;
    WindowTest test;
    const QByteArray png = pngOf({9, 9});
    prepare(test.file, [&](HistoryStore& store) { REQUIRE(store.add(pictureCopy(png, {9, 9}))); });
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    test.click("savePicture");
    QFileDialog* dialog = nullptr;
    REQUIRE(eventually([&] { return (dialog = test.window->findChild<QFileDialog*>()) != nullptr; }));
    auto* name = dialog->findChild<QLineEdit*>("fileNameEdit");
    REQUIRE(name);
    name->setText(folder.path() + "/a"); // the extension is added
    dialog->findChild<QDialogButtonBox*>("buttonBox")->button(QDialogButtonBox::Save)->click();
    CHECK(eventually([&] { return test.child("saved")->isVisible(); }));
    CHECK(QFileInfo::exists(folder.path() + "/a.png"));
    if (QFileInfo::exists(folder.path() + "/a.png"))
        CHECK(clip::test::bytesOf(folder.path() + "/a.png") == png);
}

TEST_CASE("Place that is not on this computer is refused")
{
    WindowTest test;
    prepare(test.file, [](HistoryStore& store) { REQUIRE(store.add(pictureCopy(pngOf({9, 9}), {9, 9}))); });
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    test.click("savePicture");
    QFileDialog* dialog = nullptr;
    REQUIRE(eventually([&] { return (dialog = test.window->findChild<QFileDialog*>()) != nullptr; }));
    emit dialog->urlSelected(QUrl("smb://server/share/a.png")); // like the desktop's own dialog
    CHECK(eventually([&] { return test.child("changeFailed")->isVisible(); }));
    CHECK(test.label("changeFailed") == u"Не удалось сохранить картинку: ошибка записи");
    dialog->close();
}
