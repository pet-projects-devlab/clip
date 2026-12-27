#include "file_fixture.hpp"
#include "pictures.hpp"
#include "printing.hpp"
#include "program_icons.hpp"
#include "window_fixture.hpp"

#include <QDir>
#include <QMenu>
#include <QPainter>
#include <QSemaphore>
#include <QThreadPool>

using namespace clip;
using namespace clip::app;
using namespace clip::test;
using recorder::DesktopEntries;

namespace {

const QColor red(220, 20, 20), blue(20, 20, 220);

// Desktop entries and an icon theme in a folder of the test.
class Programs {
public:
    Programs()
    {
        write("icons/clip-test/index.theme", "[Icon Theme]\nName=clip-test\nDirectories=48x48/apps\n\n[48x48/apps]\nSize=48\nType=Scalable\nMinSize=8\nMaxSize=256\n");
        QIcon::setThemeSearchPaths({folder.filePath("icons")});
        QIcon::setThemeName("clip-test");
    }
    ~Programs()
    {
        QIcon::setThemeSearchPaths(m_paths);
        QIcon::setThemeName(m_theme);
    }
    void write(const QString& path, const QByteArray& data) const
    {
        const QString full = folder.filePath(path);
        QDir().mkpath(QFileInfo(full).path());
        QFile file(full);
        REQUIRE(file.open(QIODevice::WriteOnly));
        REQUIRE(file.write(data) == data.size());
    }
    void picture(const QString& path, const QColor& colour) const
    {
        QImage image(48, 48, QImage::Format_ARGB32);
        image.fill(colour);
        write(path, {});
        REQUIRE(image.save(folder.filePath(path), "PNG"));
    }
    void themed(const QString& name, const QColor& colour) const { picture("icons/clip-test/48x48/apps/" + name + ".png", colour); }
    void install(const QString& id, const QString& icon) const
    {
        write("applications/" + id + ".desktop", "[Desktop Entry]\nType=Application\nName=" + id.toUtf8() + "\nIcon=" + icon.toUtf8() + "\n");
    }
    std::function<DesktopEntries()> reader() const
    {
        return [path = folder.filePath("applications")] { return DesktopEntries::read({path}, {"en"}); };
    }

    const QTemporaryDir folder;

private:
    const QStringList m_paths = QIcon::themeSearchPaths();
    const QString m_theme = QIcon::themeName();
};

int countOf(const QImage& image, const QColor& colour)
{
    int count = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x)
            count += image.pixelColor(x, y) == colour ? 1 : 0;
    }
    return count;
}
int countOf(QWidget* widget, const QColor& colour) { return countOf(widget->grab().toImage(), colour); }

NewEntry copyFrom(NewEntry copy, const std::optional<Program>& program)
{
    copy.program = program;
    return copy;
}

QMenu* openPrograms(WindowTest& test)
{
    test.click("program");
    REQUIRE(eventually([] { return qobject_cast<QMenu*>(QApplication::activePopupWidget()); }));
    return qobject_cast<QMenu*>(QApplication::activePopupWidget());
}

QImage rowOf(const WindowTest& test, const QString& title)
{
    const QModelIndex index = test.list().index(static_cast<int>(test.titles().indexOf(title)));
    return test.view()->viewport()->grab(test.view()->visualRect(index)).toImage();
}

} // namespace

TEST_CASE("Icon beside the program name")
{
    const Programs programs;
    programs.themed("red-icon", red);
    programs.install("org.example.red", "red-icon");
    programs.install("org.example.plain", "");
    const Files files;
    const Program withIcon{"org.example.red", "Красная"}, without{"org.example.plain", "Простая"};
    WindowTest test;
    test.outside.readPrograms = programs.reader();
    prepare(test.file, [&](HistoryStore& store) {
        REQUIRE(store.add(copyFrom(textCopy("unknown"), {})));
        REQUIRE(store.add(copyFrom(textCopy("without"), without)));
        REQUIRE(store.add(copyFrom(fileCopy({files.made("one.txt")}), withIcon)));
        REQUIRE(store.add(copyFrom(fileCopy({files.made("two.txt"), files.made("three.txt")}), withIcon)));
        REQUIRE(store.add(copyFrom(pictureCopy(pngOf({300, 200}), {300, 200}), withIcon)));
        REQUIRE(store.add(copyFrom(textCopy("with"), withIcon)));
    });
    test.open();
    for (const bool dark : {false, true}) {
        INFO((dark ? "dark" : "light"));
        test.scheme.set(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
        test.select("with");
        REQUIRE(eventually([&] { return test.window->isPreviewUpToDate() && countOf(rowOf(test, "with"), red) > 0; }));
        // 14 pixels at a font of 15; the window grows with the font.
        const int size = Look(dark, QApplication::font()).px(14);
        CHECK(countOf(rowOf(test, "with"), red) == size * size);
        CHECK(countOf(rowOf(test, "without"), red) == 0);
        CHECK(countOf(rowOf(test, "unknown"), red) == 0);

        auto* symbol = test.child<ProgramSymbol>("programIcon");
        const int large = Look(dark, QApplication::font()).px(28);
        REQUIRE(eventually([&] { return countOf(symbol, red) == large * large; }));
        CHECK(symbol->geometry().right() < test.child("previewTitle")->mapTo(symbol->parentWidget(), QPoint()).x());
        CHECK(symbol->accessibleName() == u"Красная. Окно этой программы было активно при копировании.");
        CHECK(symbol->toolTip().contains(symbol->accessibleName()));
        test.select("without");
        REQUIRE(eventually([&] { return test.window->isPreviewUpToDate() && symbol->isVisible() && countOf(symbol, red) == 0; }));
        CHECK(countOf(symbol, coloursOf(dark).mute) > 0);
        test.select("unknown");
        REQUIRE(eventually([&] { return test.window->isPreviewUpToDate() && !symbol->isVisible(); }));

        // Pictures and files name the program at another place.
        const int small = Look(dark, QApplication::font()).px(16);
        for (const auto& [row, name] : {std::pair(1, "pictureProgramIcon"), std::pair(2, "filesProgramIcon"), std::pair(3, "fileProgramIcon")}) {
            test.view()->setCurrentIndex(test.list().index(row));
            INFO(name);
            REQUIRE(eventually([&] { return test.window->isPreviewUpToDate() && test.child(name)->isVisible() && countOf(test.child(name), red) == small * small; }));
            CHECK_FALSE(symbol->isVisible());
        }

        QMenu* menu = openPrograms(test);
        REQUIRE(menu->actions().size() == 3);
        CHECK(menu->actions()[0]->icon().isNull()); // all programs
        REQUIRE(eventually([&] { return countOf(menu, red) > 100; }));
        const auto iconOf = [&](const QString& name) {
            for (const QAction* action : menu->actions()) {
                if (action->text() == name)
                    return action->icon().pixmap(16).toImage();
            }
            return QImage();
        };
        CHECK(countOf(iconOf("Красная"), red) > 100);
        CHECK(countOf(iconOf("Простая"), coloursOf(dark).mute) > 0);
        QTest::keyClick(menu, Qt::Key_Escape);
        REQUIRE(eventually([] { return !QApplication::activePopupWidget(); }));
    }
}

TEST_CASE("Window does not wait for icons")
{
    const Programs programs;
    for (int i = 0; i < 1'000; ++i) {
        const QString id = QStringLiteral("org.example.program%1").arg(i);
        programs.install(id, "icon" + QString::number(i));
        if (i < 200)
            programs.themed("icon" + QString::number(i), red);
    }
    WindowTest test;
    test.outside.readPrograms = programs.reader();
    prepare(test.file, [&](HistoryStore& store) {
        for (int i = 0; i < 200; ++i)
            REQUIRE(store.add(copyFrom(textCopy("text " + QString::number(i)), Program{QStringLiteral("org.example.program%1").arg(i), "Program"})));
    });
    test.create();
    REQUIRE(test.settled());
    PauseMeter pauses; // from here on, because the first drawing of a window with its fonts takes longer without icons too
    QElapsedTimer clock;
    clock.start();
    const int size = Look(false, QApplication::font()).px(14);
    const auto rowsWithIcons = [&] {
        int rows = 0;
        for (const int row : test.view()->rowsInView())
            rows += countOf(rowOf(test, test.list().at(row).title), red) == size * size ? 1 : 0;
        return rows;
    };
    REQUIRE(eventually([&] { return pauses.longestMs() >= 0 && test.view()->rowsInView().size() > 5; }));
    QTest::qWait(1'000);
    CHECK(pauses.longestMs() < 100);
    CHECK(rowsWithIcons() >= test.view()->rowsInView().size() - 1); // the last one may be cut off
    CHECK(clock.elapsed() < 2'000);
    pauses.restart();
    for (int i = 0; i < 20; ++i) { // all the others come into view
        QTest::keyClick(test.view(), Qt::Key_PageDown);
        QTest::qWait(20);
    }
    CHECK(pauses.longestMs() < 100);
}

TEST_CASE("Program is no longer installed")
{
    const Programs programs;
    programs.themed("red-icon", red);
    programs.install("org.example.red", "red-icon");
    WindowTest test;
    test.outside.readPrograms = programs.reader();
    prepare(test.file, [&](HistoryStore& store) { REQUIRE(store.add(copyFrom(textCopy("text"), Program{"org.example.red", "Красная"}))); });
    test.open();
    REQUIRE(eventually([&] { return countOf(rowOf(test, "text"), red) > 0; }));
    test.window->close();
    QTest::qWait(20); // so that the folder has another time
    REQUIRE(QFile::remove(programs.folder.filePath("applications/org.example.red.desktop")));
    test.window->showFresh();
    REQUIRE(test.settled());
    auto* symbol = test.child<ProgramSymbol>("programIcon");
    REQUIRE(eventually([&] {
        return test.window->isPreviewUpToDate() && symbol->isVisible() && countOf(rowOf(test, "text"), red) == 0 && countOf(symbol, red) == 0;
    }));
    CHECK(countOf(symbol, coloursOf(false).mute) > 0);
    CHECK(test.view()->model()->index(0, 0).data(EntryList::DetailsRole).toString().contains("Красная"));
    CHECK(test.label("previewDetails").contains("Красная"));
    QMenu* menu = openPrograms(test);
    CHECK(menu->actions().last()->text() == u"Красная");
    CHECK(countOf(menu, red) == 0);
    menu->close();
}

TEST_CASE("Odd icons of programs")
{
    const Programs programs;
    programs.picture("good.png", red);
    programs.write("good.svg", R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 10 10"><rect width="10" height="10" fill="#1414dc"/></svg>)");
    programs.write("broken.png", "no picture");
    programs.write("broken.svg", "<svg");
    programs.write("folder.png/file", "x");
    programs.picture("other.gif", red);
    programs.write("large.png", QByteArray(1'100'000, 'x'));
    const auto path = [&](const QString& name) { return programs.folder.filePath(name); };
    int number = 0;
    const auto shown = [&](const QString& icon) {
        const Program program{"program" + QString::number(++number), "Name"};
        programs.install(program.id, icon);
        ProgramIcons icons(programs.reader());
        QImage image(56, 56, QImage::Format_ARGB32_Premultiplied); // 28 pixels at a scale of 2
        image.setDevicePixelRatio(2);
        int changes = 0;
        QObject::connect(&icons, &ProgramIcons::changed, &icons, [&] { ++changes; });
        for (int i = 0; i < 2; ++i) {
            image.fill(Qt::white);
            QPainter painter(&image);
            icons.draw(painter, QRectF(0, 0, 28, 28), program, Qt::black);
            painter.end();
            if (i == 0)
                REQUIRE(eventually([&] { return changes > 0; }));
        }
        return image;
    };
    CHECK(countOf(shown(path("good.png")), red) == 48 * 48); // not enlarged
    CHECK(countOf(shown(path("good.svg")), blue) == 56 * 56);
    for (const QString& icon : {path("missing.png"), path("folder.png"), path("broken.png"), path("broken.svg"), path("other.gif"), path("large.png"),
                                path("good.png/x.png"), QString("no-such-icon"), QString("../../good"), QString()}) {
        INFO(icon.toStdString());
        const QImage image = shown(icon);
        CHECK(countOf(image, red) == 0);
        CHECK(countOf(image, Qt::black) > 0); // the neutral one
    }
}

TEST_CASE("Names of programs with special characters")
{
    const Programs programs;
    const QString name = QStringLiteral("<b>A</b> & \u202eB") + QString(200, u'x');
    WindowTest test;
    test.outside.readPrograms = programs.reader();
    prepare(test.file, [&](HistoryStore& store) { REQUIRE(store.add(copyFrom(textCopy("text"), Program{"a&b", name}))); });
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    const QString shown = QStringLiteral("<b>A</b> & \ufffdB"); // the turning character is replaced
    CHECK(test.view()->model()->index(0, 0).data(EntryList::DetailsRole).toString().contains(shown));
    CHECK(test.label("previewDetails").contains(shown));
    const auto* symbol = test.child<ProgramSymbol>("programIcon");
    CHECK(symbol->accessibleName().startsWith(shown));
    CHECK(symbol->toolTip().contains("&lt;b&gt;A&lt;/b&gt; &amp; \ufffdB"));
    QMenu* menu = openPrograms(test);
    CHECK(menu->actions().last()->text().startsWith("<b>A</b> && \ufffdB"));
    CHECK(menu->width() < 1'000);
    menu->setActiveAction(menu->actions().last());
    QTest::keyClick(menu, Qt::Key_Return);
    REQUIRE(test.settled());
    CHECK(test.titles() == QStringList{"text"});
    CHECK(test.child<QPushButton>("program")->text().startsWith("<b>A</b> && \ufffdB"));
}

TEST_CASE("Icons are dropped while they are read")
{
    QSemaphore mayRead;
    {
        ProgramIcons icons([&] {
            mayRead.acquire();
            return DesktopEntries();
        });
        QImage image(16, 16, QImage::Format_ARGB32_Premultiplied);
        QPainter painter(&image);
        icons.draw(painter, QRectF(0, 0, 16, 16), Program{"a", "A"}, Qt::black);
    }
    mayRead.release(10);
    REQUIRE(QThreadPool::globalInstance()->waitForDone(5'000));
    QTest::qWait(50); // nothing is told to the one that has gone
}
