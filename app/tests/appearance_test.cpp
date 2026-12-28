#include "appearance.hpp"
#include "file_view.hpp"
#include "filter_bar.hpp"
#include "picture_view.hpp"
#include "pictures.hpp"
#include "printing.hpp"
#include "program_icons.hpp"
#include "theme.hpp"
#include "window_fixture.hpp"

#include <QBoxLayout>
#include <QCalendarWidget>
#include <QDialog>
#include <QMenu>
#include <QScopeGuard>
#include <QSignalSpy>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

TEST_CASE("Chosen theme stays")
{
    WindowTest test;
    prepare(test.file, [](HistoryStore& store) { REQUIRE(store.add(textCopy("text"))); });
    test.scheme.set(Qt::ColorScheme::Light);
    test.open();
    QSignalSpy changed(&test.scheme, &AppearanceSource::changed);
    const auto check = [&](bool dark, int changes) {
        CHECK(test.scheme.isDark() == dark);
        CHECK(test.scheme.look().isDark() == dark);
        CHECK(test.view()->palette().color(QPalette::Window) == coloursOf(dark).win);
        CHECK(changed.size() == changes);
    };
    test.scheme.choose({.theme = Theme::Dark});
    check(true, 1);
    test.scheme.set(Qt::ColorScheme::Dark);
    check(true, 1);
    test.scheme.set(Qt::ColorScheme::Light);
    check(true, 1);
    test.scheme.choose({.theme = Theme::Light});
    check(false, 2);
    test.scheme.set(Qt::ColorScheme::Dark);
    check(false, 2);
    test.scheme.choose({});
    check(true, 3);

    test.scheme.choose({}); // nothing else than before
    check(true, 3);
    test.scheme.choose({.density = Density::Compact}); // of the same theme
    check(true, 4);
    CHECK((test.scheme.chosen() == Appearance{.density = Density::Compact}));
}

TEST_CASE("Text sizes follow the font of the system")
{
    const QFont before = QApplication::font();
    const auto restore = qScopeGuard([&] { QApplication::setFont(before); });
    struct Expected { int system, small, normal, large; };
    for (const auto& [system, small, normal, large] : {Expected{10, 9, 10, 12}, {13, 12, 13, 16}, {15, 14, 15, 18}, {20, 18, 20, 24}}) {
        QFont font = before;
        font.setPixelSize(system);
        QApplication::setFont(font);
        for (const auto& [size, title] : {std::pair(TextSize::Small, small), {TextSize::Normal, normal}, {TextSize::Large, large}}) {
            CAPTURE(system, static_cast<int>(size));
            AppearanceSource source;
            source.choose({.textSize = size});
            CHECK(source.look().font(15).pixelSize() == title);
            CHECK(source.look().px(15) == title);
            CHECK(source.look().font(12).pixelSize() >= 9);
        }
    }
}

namespace {

// Everything that a user can learn of the parts without seeing them.
QStringList wordsIn(const QWidget& root)
{
    QStringList result;
    for (const QWidget* widget : root.findChildren<QWidget*>()) {
        if (widget->isHidden())
            continue;
        const auto* label = qobject_cast<const QLabel*>(widget);
        const auto* button = qobject_cast<const QAbstractButton*>(widget);
        result << QStringList{widget->metaObject()->className(), widget->objectName(), widget->accessibleName(), widget->toolTip(),
                              label ? label->text() : button ? button->text() : QString()}.join(u'|');
    }
    return result;
}

struct PartChoice {
    TextSize size;
    bool isDark;
    Language language;
    Look look() const { return Look(isDark, QApplication::font(), size); }
};

// A part of the main window in a window of its own.
class PartWindow : public QWidget {
public:
    using Make = std::function<QWidget*(const Wording&)>;
    // Gives the part its contents, as the main window does again after each change.
    using Fill = std::function<void(QWidget*, const Wording&)>;

    PartWindow(const PartChoice& choice, const Make& make, Fill fill)
        : m_wording(choice.language), m_part(make(m_wording)), m_fill(std::move(fill))
    {
        auto* rows = new QVBoxLayout(this);
        rows->addWidget(m_part);
        take(choice.look());
        resize(900, 420);
        show();
        REQUIRE(QTest::qWaitForWindowExposed(this));
    }
    void change(const PartChoice& choice)
    {
        m_wording.setLanguage(choice.language);
        take(choice.look());
    }
    QImage picture()
    {
        // Only one of two windows can have the keyboard and the mouse.
        if (QWidget* focused = focusWidget())
            focused->clearFocus();
        QTest::qWait(30);
        for (QWidget* widget : findChildren<QWidget*>())
            widget->setAttribute(Qt::WA_UnderMouse, false);
        return grab().toImage();
    }

private:
    void take(const Look& look)
    {
        QApplication::setPalette(paletteOf(look.colours()));
        setStyleSheet(styleSheetOf(look));
        applyLook(this, look);
        m_fill(m_part, m_wording);
    }

    Wording m_wording;
    QWidget* m_part;
    Fill m_fill;
};

const PartChoice first{TextSize::Normal, false, Language::Russian};
const PartChoice further[] = {{TextSize::Large, false, Language::Russian}, {TextSize::Large, true, Language::Russian}, {TextSize::Large, true, Language::English},
                          {TextSize::Small, false, Language::English}, {TextSize::Normal, false, Language::Russian}};

} // namespace

TEST_CASE("Changed parts equal new ones")
{
    ProgramIcons icons([] { return recorder::DesktopEntries(); });
    const auto noFill = [](QWidget*, const Wording&) {};
    const auto picture = [](const Wording& wording) { return new PictureView(wording); };
    const auto view = [](QWidget* part) { return static_cast<PictureView*>(part); };

    EntrySummary one, three;
    one.id = 1;
    three.id = 2;
    one.type = three.type = EntryType::Files;
    one.fileCount = 1;
    one.title = "report.pdf";
    three.fileCount = 3;
    three.title = "report.pdf, plan.docx, photos";
    three.filesSize = 2'100'000;
    one.program = three.program = Program{"mail", "Mail"};
    const QList<FileDetails> files{{"file:///data/report.pdf", false, 1'000'000, 1'000}, {"file:///data/plan.docx", false, 1'100'000, 1'000},
                                   {"file:///data/photos", true, {}, {}}};
    const QList<FileNow> states{{FileState::Unchanged, false, 1'000'000, 1'000}, {FileState::NotFound, false, {}, {}}, {FileState::InPlace, true, {}, {}}};
    const auto heading = [&](const EntrySummary& entry) {
        return [&](QWidget* part, const Wording& wording) {
            auto* shown = static_cast<FileHeading*>(part);
            shown->show(entry, files.first(entry.fileCount), {wording.time(QDateTime(QDate(2026, 12, 27), QTime(14, 32)))}, {});
            shown->setNow(states.first(entry.fileCount));
        };
    };
    const auto fileView = [&](const EntrySummary& entry) {
        return [&](QWidget* part, const Wording& wording) {
            auto* shown = static_cast<FileView*>(part);
            shown->show(entry, files.first(entry.fileCount), {wording.time(QDateTime(QDate(2026, 12, 27), QTime(14, 32)))}, {});
            shown->setNow(states.first(entry.fileCount));
        };
    };
    const auto makeHeading = [&](const Wording& wording) { return new FileHeading(wording, icons); };
    const auto makeView = [&](const Wording& wording) { return new FileView(wording, icons); };

    struct Part {
        const char* name;
        PartWindow::Make make;
        PartWindow::Fill fill;
        std::function<void(QWidget*)> once; // what the part itself has to remember
    };
    const Part parts[] = {
        {"filters", [&](const Wording& wording) { return new FilterBar(wording, icons); }, noFill,
         [](QWidget* part) { static_cast<FilterBar*>(part)->findChild<QPushButton*>("chipPictures")->click(); }},
        {"heading of a file", makeHeading, heading(one), {}},
        {"heading of files", makeHeading, heading(three), {}},
        {"a file", makeView, fileView(one), {}},
        {"files", makeView, fileView(three), {}},
        {"picture", picture, noFill, [&](QWidget* part) { view(part)->setPicture(filled({300, 200}, Qt::red)); }},
        {"picture on its way", picture, noFill, [&](QWidget* part) { view(part)->expect(); QTest::qWait(400); }},
        {"picture that cannot be shown", picture, noFill, [&](QWidget* part) { view(part)->setPicture({}); }},
    };
    for (const auto& [name, make, fill, once] : parts) {
        QWidget* changing = nullptr;
        PartWindow changed(first, [&](const Wording& wording) { return changing = make(wording); }, fill);
        if (once)
            once(changing);
        for (const PartChoice& choice : further) {
            INFO(name << ": text size " << static_cast<int>(choice.size) << (choice.isDark ? ", dark" : ", light") << (choice.language == Language::Russian ? ", Russian" : ", English"));
            changed.change(choice);
            QWidget* part = nullptr;
            PartWindow made(choice, [&](const Wording& wording) { return part = make(wording); }, fill);
            if (once)
                once(part);
            CHECK(changing->minimumSizeHint() == part->minimumSizeHint());
            CHECK(changing->minimumSize() == part->minimumSize());
            CHECK(changing->accessibleName() == part->accessibleName());
            CHECK(wordsIn(changed) == wordsIn(made));
            CHECK(changed.picture() == made.picture());
        }
    }
}

TEST_CASE("Open dates dialog follows a change")
{
    ProgramIcons icons([] { return recorder::DesktopEntries(); });
    const QDate today(2026, 12, 27), firstDay(2026, 11, 3), lastDay(2026, 12, 5);
    FilterBar* bar = nullptr;
    PartWindow window(first, [&](const Wording& wording) { return bar = new FilterBar(wording, icons); }, [](QWidget*, const Wording&) {});
    bar->setToday(today);
    window.activateWindow();
    REQUIRE(QTest::qWaitForWindowActive(&window));
    QTest::mouseClick(bar->findChild<QPushButton*>("time"), Qt::LeftButton);
    REQUIRE(eventually([] { return QApplication::activePopupWidget(); }));
    auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
    REQUIRE(menu);
    menu->setActiveAction(menu->actions().last());
    QTest::keyClick(menu, Qt::Key_Return);
    REQUIRE(eventually([&] { return bar->findChild<QDialog*>() && bar->findChild<QDialog*>()->isVisible(); }));
    const QPointer<QDialog> dialog = bar->findChild<QDialog*>();
    dialog->findChild<QCalendarWidget*>("firstDay")->setSelectedDate(firstDay);
    dialog->findChild<QCalendarWidget*>("lastDay")->setSelectedDate(lastDay);
    dialog->findChild<QPushButton*>("choose")->setFocus();

    for (const PartChoice& choice : further) {
        INFO("text size " << static_cast<int>(choice.size) << (choice.isDark ? ", dark" : ", light") << (choice.language == Language::Russian ? ", Russian" : ", English"));
        window.change(choice);
        REQUIRE(dialog);
        CHECK(dialog->isVisible());
        CHECK(dialog->focusWidget() == dialog->findChild<QPushButton*>("choose"));
        CHECK(dialog->findChild<QCalendarWidget*>("firstDay")->selectedDate() == firstDay);
        CHECK(dialog->findChild<QCalendarWidget*>("lastDay")->selectedDate() == lastDay);

        FilterBar* other = nullptr;
        PartWindow made(choice, [&](const Wording& wording) { return other = new FilterBar(wording, icons); }, [](QWidget*, const Wording&) {});
        QDialog* expected = askForDates(other, Wording(choice.language), choice.look(), today, firstDay, lastDay, [](QDate, QDate) {});
        REQUIRE(QTest::qWaitForWindowExposed(expected));
        QTest::qWait(30);
        CHECK(dialog->windowTitle() == expected->windowTitle());
        CHECK(dialog->font() == expected->font());
        CHECK(dialog->size() == expected->size());
        expected->findChild<QPushButton*>("choose")->setFocus();
        CHECK(wordsIn(*dialog) == wordsIn(*expected));
        CHECK(dialog->grab().toImage() == expected->grab().toImage());
        delete expected;
    }
    QTest::mouseClick(dialog->findChild<QPushButton*>("choose"), Qt::LeftButton);
    CHECK(bar->filters().time == TimeChoice::Dates);
    CHECK(bar->filters().firstDay == firstDay);
    CHECK(bar->filters().lastDay == lastDay);
}
