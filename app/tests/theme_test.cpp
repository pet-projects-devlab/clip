#include "controls.hpp"
#include "file_fixture.hpp"
#include "file_types.hpp"
#include "icons.hpp"
#include "picture_view.hpp"
#include "pictures.hpp"
#include "printing.hpp"
#include "quick_fixture.hpp"
#include "theme.hpp"

#include <QImage>

#include <cmath>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

// WCAG 2: relative luminance and contrast.
double luminance(const QColor& colour)
{
    const auto part = [](double value) { return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4); };
    return 0.2126 * part(colour.redF()) + 0.7152 * part(colour.greenF()) + 0.0722 * part(colour.blueF());
}

double contrast(const QColor& a, const QColor& b)
{
    const double first = luminance(a), second = luminance(b);
    return (std::max(first, second) + 0.05) / (std::min(first, second) + 0.05);
}

} // namespace

TEST_CASE("Contrast of text and focus")
{
    CHECK(std::abs(contrast(Qt::white, Qt::black) - 21) < 0.01);
    CHECK(std::abs(contrast(QColor("#777777"), Qt::white) - 4.48) < 0.01);

    int texts = 0, rings = 0;
    for (const bool dark : {false, true}) {
        const Colours& colours = coloursOf(dark);
        for (const ColourPair& pair : colourPairs()) {
            INFO((dark ? "dark: " : "light: ") << pair.name);
            CHECK(contrast(colours.*pair.front, colours.*pair.back) >= (pair.isRing ? 3.0 : 4.5));
            ++(pair.isRing ? rings : texts);
        }
    }
    for (const QColor& band : bandColours()) {
        INFO(band.name().toStdString());
        CHECK(contrast(Qt::white, band) >= 4.5);
        ++texts;
    }
    CHECK(texts >= 2 * 14 + 8);
    CHECK(rings >= 2 * 4);
}

TEST_CASE("Icons have the given colour and a sharp size")
{
    for (const Icon name : {Icon::Text, Icon::Link, Icon::Image, Icon::File, Icon::Search, Icon::Pin, Icon::Clock, Icon::Copy,
                            Icon::Trash, Icon::Chevron, Icon::Close, Icon::Warning, Icon::Pause, Icon::Resume, Icon::Menu, Icon::Save, Icon::Open, Icon::ShowInFolder, Icon::App}) {
        const QImage image = icon(name, QColor(200, 0, 0)).pixmap(QSize(24, 24), 2.0).toImage();
        INFO("icon " << static_cast<int>(name));
        CHECK(image.size() == QSize(48, 48));
        int drawn = 0;
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                const QColor pixel = image.pixelColor(x, y);
                if (pixel.alpha() == 255 && pixel.red() == 200 && pixel.green() == 0)
                    ++drawn;
            }
        }
        CHECK(drawn > 20);
    }
    CHECK_FALSE(programIcon().pixmap(32).toImage().isNull());
}

TEST_CASE("Theme follows the desktop")
{
    WindowTest test;
    prepare(test.file, [](HistoryStore& store) { REQUIRE(store.add(formattedCopy("text", "<table border=1><tr><td>text</td></tr></table>"))); });
    test.open();
    const auto check = [&](bool dark) {
        INFO((dark ? "dark" : "light"));
        REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
        QTest::qWait(50);
        const Colours& colours = coloursOf(dark);
        const auto countOf = [](QWidget* widget, const QColor& colour, int tolerance = 0) {
            const QImage image = widget->grab().toImage();
            int count = 0;
            for (int y = 0; y < image.height(); ++y) {
                for (int x = 0; x < image.width(); ++x) {
                    const QColor pixel = image.pixelColor(x, y);
                    count += std::abs(pixel.red() - colour.red()) <= tolerance && std::abs(pixel.green() - colour.green()) <= tolerance
                            && std::abs(pixel.blue() - colour.blue()) <= tolerance ? 1 : 0;
                }
            }
            return count;
        };
        for (const bool other : {false, true}) {
            const Colours& these = coloursOf(other);
            const bool expected = other == dark;
            CHECK((countOf(test.window.get(), these.win) > 20'000) == expected);
            CHECK((countOf(test.child("previewText"), these.field) > 20'000) == expected);
            CHECK((countOf(test.view(), these.accbg) > 2'000) == expected);
            CHECK((countOf(test.view(), these.win) > 20'000) == expected);
        }
        // Thin lines and letters are smoothed, so they only come near their colour.
        CHECK(countOf(test.child("previewText"), colours.ink, 30) > 5);
        CHECK(countOf(test.child("pin"), colours.ink, 30) > 5);
        CHECK(countOf(test.child("chipText"), colours.ink, 30) > 5);
        CHECK(test.search()->palette().color(QPalette::Text) == colours.ink);
    };
    check(false);
    test.scheme.set(Qt::ColorScheme::Dark);
    check(true);
    test.scheme.set(Qt::ColorScheme::Unknown);
    check(false);
    test.scheme.set(Qt::ColorScheme::Dark);
    check(true);
}

TEST_CASE("Start on a dark desktop")
{
    WindowTest test;
    prepare(test.file, [](HistoryStore& store) { REQUIRE(store.add(textCopy("text"))); });
    // As in the program: what the desktop wants is asked for when the window has been built.
    test.beforeOpening = [&](HistoryService&) { test.scheme.set(Qt::ColorScheme::Dark); };
    test.open();
    const Colours& colours = coloursOf(true);
    const auto check = [&] {
        QTest::qWait(50);
        int labels = 0;
        for (const Label* label : test.window->findChildren<Label*>()) {
            if (!label->isVisible() || label->text().isEmpty())
                continue;
            ++labels;
            const QColor colour = label->palette().color(QPalette::WindowText);
            INFO(label->objectName().toStdString() << " '" << label->text().toStdString() << "' " << colour.name().toStdString());
            CHECK((colour == colours.ink || colour == colours.mute));
        }
        CHECK(labels >= 6);
    };
    check();
    test.searchFor("nothing like it");
    REQUIRE(test.child("message")->isVisible());
    check();
}

// The same for the small window: with a list, with nothing found, and with a failure.
TEST_CASE("Every text of the small window has the colours of the theme")
{
    QApplication::setCursorFlashTime(0);
    const auto pictures = [](bool dark, bool isToldWhileOpen) {
        const auto wanted = dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light;
        const auto other = dark ? Qt::ColorScheme::Light : Qt::ColorScheme::Dark;
        const Colours& colours = coloursOf(dark);
        QuickTest test;
        test.scheme.set(wanted);
        prepare(test.file, [&](HistoryStore& store) { REQUIRE(store.add(textCopy("first"))); });
        test.begin();
        test.show();
        QList<QImage> result;
        const auto take = [&](int minLabels) {
            if (isToldWhileOpen) {
                test.scheme.set(other);
                QTest::qWait(20);
                test.scheme.set(wanted);
            }
            QTest::qWait(50);
            int labels = 0;
            for (const Label* label : test.quick->findChildren<Label*>()) {
                if (!label->isVisible() || label->text().isEmpty())
                    continue;
                ++labels;
                const QColor colour = label->palette().color(QPalette::WindowText);
                INFO(label->objectName().toStdString() << " '" << label->text().toStdString() << "' " << colour.name().toStdString());
                CHECK((colour == colours.ink || colour == colours.mute || colour == colours.later));
            }
            CHECK(labels >= minLabels);
            result << test.quick->grab().toImage();
        };
        take(2);
        test.typeWord("nothing like it");
        REQUIRE(test.isSettled());
        take(3);
        return result;
    };
    for (const bool dark : {true, false}) {
        const QList<QImage> right = pictures(dark, false), changed = pictures(dark, true);
        for (qsizetype i = 0; i < right.size(); ++i) {
            INFO((dark ? "dark" : "light") << ", picture " << i);
            CHECK(right[i] == changed[i]);
        }
    }
}

TEST_CASE("Every text has the colours of the theme")
{
    enum class Told { BeforeBuilding, BeforeShowing, WhileOpen };
    const Files files; // the same for all, because their folder is shown
    const FileDetails here = files.made("here.txt"), gone = files.made("gone.txt"), changed = files.made("changed.txt");
    files.remove("gone.txt");
    files.write("changed.txt", "longer than before");
    // The window with a list, with an offer to undo, and with nothing found.
    const auto pictures = [&](bool dark, Told told) {
        const auto wanted = dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light;
        const auto other = dark ? Qt::ColorScheme::Light : Qt::ColorScheme::Dark;
        const Colours& colours = coloursOf(dark);
        RecordingWindow test;
        test.settings.extension.holdMs = 10;
        test.scheme.set(told == Told::BeforeBuilding ? wanted : other);
        prepare(test.file, [&](HistoryStore& store) {
            REQUIRE(store.add(textCopy("first")));
            REQUIRE(store.add(fileCopy({here})));
            REQUIRE(store.add(fileCopy({gone})));
            REQUIRE(store.add(fileCopy({here, gone, changed})));
            REQUIRE(store.add(pictureCopy(pngOf({300, 200}), {300, 200})));
            REQUIRE(store.add(pictureCopy("no picture", {300, 200})));
            REQUIRE(store.add(formattedCopy("second", "<b>second</b>", 2)));
        });
        test.beforeOpening = [&, attach = test.beforeOpening](HistoryService& service) {
            attach(service);
            if (told == Told::BeforeShowing)
                test.scheme.set(wanted);
        };
        test.open();
        test.connectRecorder();
        QList<QImage> result;
        const auto take = [&](int minLabels) {
            if (told == Told::WhileOpen) {
                test.scheme.set(other);
                QTest::qWait(20);
                test.scheme.set(wanted);
            }
            REQUIRE(eventually([&] {
                return test.window->isUpToDate() && test.window->isPreviewUpToDate() && test.window->contents().pictureCount() == 1;
            }));
            QTest::qWait(50);
            int labels = 0;
            for (const Label* label : test.window->findChildren<Label*>()) {
                if (!label->isVisible() || label->text().isEmpty())
                    continue;
                ++labels;
                const QColor colour = label->palette().color(QPalette::WindowText);
                INFO(label->objectName().toStdString() << " '" << label->text().toStdString() << "' " << colour.name().toStdString());
                const bool isState = label->objectName() == u"fileState";
                const bool isWarning = label->objectName() == u"extension" || label->objectName() == u"recordingState";
                CHECK((colour == colours.ink || colour == colours.mute || (isState && colour == colours.acc) || ((isState || isWarning) && colour == colours.later)));
            }
            CHECK(labels >= minLabels);
            result << test.window->grab().toImage();
        };
        take(8);
        test.recorder->send(handover::State{handover::RecorderState::NotWorking, "extension-version"});
        REQUIRE(eventually([&] { return test.child("extension")->isVisible(); }));
        take(9);
        test.recorder->send(handover::State{handover::RecorderState::Recording, {}});
        REQUIRE(eventually([&] { return !test.child("extension")->isVisible(); }));
        test.press(Qt::Key_Delete);
        REQUIRE(eventually([&] { return test.child("undoOffer")->isVisible(); }));
        take(9);
        // The deletion has selected the picture that cannot be shown, with its note.
        REQUIRE(eventually([&] { return test.child("pictureNote")->isVisible(); }));
        take(18);
        test.press(Qt::Key_Down);
        REQUIRE(eventually([&] { return test.child<PictureView>("picture")->hasPicture(); }));
        take(17);
        // Files in every state.
        for (const auto& [name, state] : {std::pair("three", "Не найдено: 1; Изменено: 1"), std::pair("gone.txt", "Файл не найден"),
                                          std::pair("here.txt", "✓ Файл на месте, после копирования не менялся")}) {
            test.press(Qt::Key_Down);
            INFO(name);
            REQUIRE(eventually([&] { return test.child("fileState")->isVisible() && test.label("fileState") == state; }));
            take(11);
        }
        test.searchFor("nothing like it");
        REQUIRE(test.child("message")->isVisible());
        take(7);
        return result;
    };
    QApplication::setCursorFlashTime(0); // or the pictures would differ by the cursor
    for (const bool dark : {true, false}) {
        const QList<QImage> right = pictures(dark, Told::BeforeBuilding);
        for (const Told told : {Told::BeforeShowing, Told::WhileOpen}) {
            const QList<QImage> these = pictures(dark, told);
            REQUIRE(these.size() == right.size());
            for (qsizetype i = 0; i < these.size(); ++i) {
                INFO((dark ? "dark" : "light") << ", told " << (told == Told::BeforeShowing ? "before showing" : "while open") << ", picture " << i);
                CHECK(these[i] == right[i]);
            }
        }
    }
}
