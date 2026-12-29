#include "appearance.hpp"
#include "file_fixture.hpp"
#include "file_view.hpp"
#include "filter_bar.hpp"
#include "picture_view.hpp"
#include "pictures.hpp"
#include "printing.hpp"
#include "program.hpp"
#include "played_gnome.hpp"
#include "played_paste.hpp"
#include "program_icons.hpp"
#include "quick_window.hpp"
#include "recording_window_fixture.hpp"
#include "settings_window.hpp"
#include "theme.hpp"
#include "window_fixture.hpp"
#include "words_shown.hpp"

#include <QBoxLayout>
#include <QCalendarWidget>
#include <QClipboard>
#include <QDialog>
#include <QMenu>
#include <QRadioButton>
#include <QScopeGuard>
#include <QScreen>
#include <QScrollBar>
#include <QSignalSpy>
#include <QSplitter>
#include <QTextEdit>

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

// Where two pictures differ and how both windows are, for a difference that comes too rarely to be looked at.
std::string differenceOf(PartWindow& changed, PartWindow& made, const QImage& one, const QImage& two)
{
    QString said;
    QDebug say(&said);
    QRect area;
    if (one.size() == two.size()) {
        for (int y = 0; y < one.height(); ++y)
            for (int x = 0; x < one.width(); ++x)
                if (one.pixel(x, y) != two.pixel(x, y))
                    area |= QRect(x, y, 1, 1);
    }
    say << "sizes" << one.size() << two.size() << "formats" << one.format() << two.format() << "differ in" << area;
    for (PartWindow* window : {&changed, &made}) {
        say << "\n" << (window == &made ? "new" : "changed") << window->geometry() << window->isActiveWindow() << window->palette().color(QPalette::Window);
        for (const QWidget* widget : window->findChildren<QWidget*>())
            say << "\n " << widget << widget->geometry() << widget->sizeHint() << widget->isVisible() << widget->underMouse() << widget->hasFocus();
    }
    QTest::qWait(500);
    const QImage oneLater = changed.picture(), twoLater = made.picture();
    say << "\nhalf a second later: equal" << (oneLater == twoLater) << "changed as before" << (oneLater == one) << "new as before" << (twoLater == two);
    return said.toStdString();
}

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
            const QImage one = changed.picture(), two = made.picture();
            INFO((one == two ? std::string() : differenceOf(changed, made, one, two)));
            CHECK(one == two);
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

namespace {

const QDateTime noon(QDate(2026, 12, 27), QTime(12, 0));

// Rows of three heights: every third one is a file, every fourth of the others a picture.
void fillWithAll(HistoryStore& store, int count)
{
    for (int i = count; i >= 1; --i) {
        const qint64 copied = noon.addSecs(-60 * i).toMSecsSinceEpoch();
        NewEntry entry = textCopy(QString("item %1").arg(i), copied);
        if (i % 3 == 0)
            entry = fileCopy({{Files::uriOf(QString("/nowhere/item %1.txt").arg(i)), false, 10, 1'000}}, copied);
        else if (i % 4 == 0)
            entry = pictureCopy(pngOf({40 + i, 30}), {40 + i, 30}, "image/png", copied);
        entry.program = Program{"editor", "Editor"};
        REQUIRE(store.add(entry));
    }
}

std::string said(const Appearance& appearance)
{
    QStringList words;
    for (const auto& [key, word] : wordsOf(appearance).asKeyValueRange())
        words << key + u'=' + word;
    return words.join(u' ').toStdString();
}

// What the user looks at in the list.
struct Looked {
    qint64 first = 0; // the first row in view
    qint64 selected = 0;
    bool isSelectedInView = false;
    int scrolled = 0;

    explicit Looked(const WindowTest& test)
    {
        const QList<int> rows = test.view()->rowsInView();
        first = rows.isEmpty() ? 0 : test.list().at(rows.first()).id;
        if (const QModelIndex current = test.view()->currentIndex(); current.isValid()) {
            selected = test.list().at(current.row()).id;
            const QRect area = test.view()->visualRect(current);
            isSelectedInView = area.top() >= 0 && area.bottom() < test.view()->viewport()->height();
        }
        scrolled = test.view()->verticalScrollBar()->value();
    }
};

// One after the other, so that rows get higher and lower.
const Appearance manyAppearances[] = {
    {.theme = Theme::Dark},
    {.theme = Theme::Dark, .textSize = TextSize::Large},
    {.theme = Theme::Dark, .textSize = TextSize::Large, .density = Density::Compact},
    {.theme = Theme::Dark, .textSize = TextSize::Large, .density = Density::Compact, .hasRowDetails = false},
    {.theme = Theme::Light, .textSize = TextSize::Small, .density = Density::Compact, .hasRowDetails = false},
    {.theme = Theme::Light, .textSize = TextSize::Small},
    {},
};

} // namespace

TEST_CASE("Appearance changes while the user is at work")
{
    WindowTest test;
    test.clock = [] { return noon; };
    test.timings.undoMs = 6'000;
    prepare(test.file, [](HistoryStore& store) {
        fillWithAll(store, 120);
        REQUIRE(store.add(textCopy("something else", noon.toMSecsSinceEpoch())));
    });
    test.open();
    test.searchFor("item");
    test.click("time");
    REQUIRE(eventually([] { return QApplication::activePopupWidget(); }));
    auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
    REQUIRE(menu);
    menu->setActiveAction(menu->actions()[1]); // today
    QTest::keyClick(menu, Qt::Key_Return);
    REQUIRE(test.settled());
    const Filters filters = test.window->findChild<FilterBar*>()->filters();
    REQUIRE(filters.time == TimeChoice::Today);

    test.view()->setCurrentIndex(test.list().index(5));
    QElapsedTimer sinceDeletion;
    test.press(Qt::Key_Delete);
    REQUIRE(eventually([&] { return test.child("undoOffer")->isVisible(); }));
    sinceDeletion.start();
    QScrollBar* bar = test.view()->verticalScrollBar();
    bar->setValue(1'007);
    const QList<int> rows = test.view()->rowsInView();
    REQUIRE(rows.size() > 6);
    // Its entry comes with the rows, which must not be scrolled for it.
    test.view()->setCurrentIndex(test.list().index(rows[rows.size() / 2]));
    const Looked before(test);
    REQUIRE(before.isSelectedInView);
    for (const Appearance& appearance : manyAppearances) {
        INFO(said(appearance));
        test.scheme.choose(appearance);
        QTest::qWait(60);
        const Looked now(test);
        CHECK(now.first == before.first);
        CHECK(now.selected == before.selected);
        CHECK(now.isSelectedInView);
        CHECK(test.search()->text() == u"item");
        CHECK(test.search()->hasFocus());
        CHECK(test.window->findChild<FilterBar*>()->filters() == filters);
        CHECK(test.child("undoOffer")->isVisible());
        CHECK(eventually([&] { return test.window->isPreviewUpToDate(); }));
        CHECK((test.search()->font().pixelSize() == Look(false, QApplication::font(), appearance.textSize).font(15).pixelSize()));
        EntryDelegate expected(Look(false, QApplication::font(), appearance.textSize));
        expected.setStyle({.density = appearance.density, .hasDetails = appearance.hasRowDetails});
        CHECK(static_cast<const EntryDelegate*>(test.view()->itemDelegate())->rowHeight() == expected.rowHeight());

        const Language language = test.wording->language() == Language::Russian ? Language::English : Language::Russian;
        test.wording->setLanguage(language);
        QTest::qWait(30);
        const Looked then(test);
        CHECK(then.first == before.first);
        CHECK(then.selected == before.selected);
        CHECK(then.scrolled == now.scrolled);
        CHECK(test.search()->text() == u"item");
        CHECK(test.search()->hasFocus());
        CHECK(test.window->findChild<FilterBar*>()->filters() == filters);
        CHECK(test.label("undoOffer") == Wording(language)(text::entryDeleted));
    }
    CHECK(sinceDeletion.elapsed() < 5'500);
    CHECK(eventually([&] { return !test.child("undoOffer")->isVisible(); }, 8'000));
    CHECK(sinceDeletion.elapsed() > 5'500);
    CHECK(sinceDeletion.elapsed() < 7'000);
}

// The rows of buttons and hints around the list get their new heights only a moment later.
TEST_CASE("Selected entry at the lower edge stays in view")
{
    WindowTest test;
    test.clock = [] { return noon; };
    prepare(test.file, [](HistoryStore& store) { fillWithAll(store, 120); });
    test.open();
    QScrollBar* bar = test.view()->verticalScrollBar();
    const auto selectLowest = [&] {
        QTest::qWait(60);
        bar->setValue(1'007);
        for (const int row : test.view()->rowsInView()) {
            const QRect area = test.view()->visualRect(test.list().index(row));
            if (area.top() >= 0 && area.bottom() < test.view()->viewport()->height())
                test.view()->setCurrentIndex(test.list().index(row));
        }
        REQUIRE(Looked(test).isSelectedInView);
        REQUIRE(bar->value() == 1'007);
    };
    SECTION("look")
    {
        for (const Appearance& appearance : manyAppearances) {
            INFO(said(appearance));
            selectLowest();
            test.scheme.choose(appearance);
            QTest::qWait(60);
            CHECK(Looked(test).isSelectedInView);
        }
    }
    SECTION("language")
    {
        // In some of these widths the filters need two rows in one language only.
        for (int width = 800; width <= 1'150; width += 25) {
            test.window->resize(width, 750);
            REQUIRE(eventually([&] { return test.window->width() == width; }));
            for (const Language language : {Language::English, Language::Russian}) {
                INFO("width " << width << ", language " << int(language));
                selectLowest();
                test.wording->setLanguage(language);
                QTest::qWait(60);
                CHECK(Looked(test).isSelectedInView);
            }
        }
    }
}

TEST_CASE("Setting of the small window leaves the main one alone")
{
    WindowTest test;
    prepare(test.file, [](HistoryStore& store) { REQUIRE(store.add(textCopy(QString("word ").repeated(3'000)))); });
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    auto* text = test.child<QTextEdit>("previewText");
    text->selectAll();
    text->verticalScrollBar()->setValue(50);
    test.scheme.choose({.quickEntries = 12});
    QTest::qWait(100);
    CHECK(text->textCursor().hasSelection());
    CHECK(text->verticalScrollBar()->value() == 50);
    test.scheme.choose({.density = Density::Compact, .quickEntries = 12}); // only the list
    QTest::qWait(100);
    CHECK(text->textCursor().hasSelection());
}

TEST_CASE("Place in the list at its ends and without a selection in view")
{
    const auto open = [](WindowTest& test, int entries) {
        test.clock = [] { return noon; };
        prepare(test.file, [&](HistoryStore& store) { fillWithAll(store, entries); });
        test.open();
    };
    SECTION("at the top, with the selected row below")
    {
        WindowTest test;
        open(test, 60);
        test.view()->setCurrentIndex(test.list().index(2));
        test.view()->verticalScrollBar()->setValue(0);
        for (const Appearance& appearance : manyAppearances) {
            INFO(said(appearance));
            test.scheme.choose(appearance);
            CHECK(Looked(test).scrolled == 0);
        }
    }
    SECTION("at the end")
    {
        WindowTest test;
        open(test, 60);
        QScrollBar* bar = test.view()->verticalScrollBar();
        bar->setValue(bar->maximum());
        for (const Appearance& appearance : manyAppearances) {
            INFO(said(appearance));
            const qint64 first = Looked(test).first;
            test.scheme.choose(appearance);
            // Lower rows: more of them come into view from above.
            CHECK((Looked(test).first == first || bar->value() == bar->maximum()));
        }
    }
    SECTION("less than one page")
    {
        WindowTest test;
        open(test, 3);
        for (const Appearance& appearance : manyAppearances) {
            INFO(said(appearance));
            test.scheme.choose(appearance);
            CHECK(Looked(test).scrolled == 0);
            CHECK(test.view()->rowsInView().size() == 3);
        }
    }
    SECTION("the selected row is far away")
    {
        WindowTest test;
        open(test, 120);
        const qint64 selected = Looked(test).selected;
        test.view()->verticalScrollBar()->setValue(2'003);
        const qint64 first = Looked(test).first;
        for (const Appearance& appearance : manyAppearances) {
            INFO(said(appearance));
            test.scheme.choose(appearance);
            CHECK(Looked(test).first == first);
            CHECK(Looked(test).selected == selected);
            CHECK_FALSE(Looked(test).isSelectedInView);
        }
    }
    SECTION("nothing is selected, because there is nothing")
    {
        WindowTest test;
        open(test, 0);
        for (const Appearance& appearance : manyAppearances)
            test.scheme.choose(appearance);
        CHECK(test.child("message")->isVisible());
    }
}

TEST_CASE("Appearance changes while something is on its way")
{
    WindowTest test;
    test.clock = [] { return noon; };
    prepare(test.file, [](HistoryStore& store) { fillWithAll(store, 60); });
    test.open();
    const Appearance &one = manyAppearances[3], &other = manyAppearances[4];
    const auto isReady = [&] {
        const auto pictures = std::ranges::count_if(test.view()->rowsInView(), [&](int row) { return test.list().at(row).type == EntryType::Image; });
        return test.window->isPreviewUpToDate() && test.window->contents().pictureCount() >= pictures;
    };
    SECTION("the list")
    {
        Occupied store(*test.service);
        test.type("item 2");
        QTest::qWait(300);
        test.scheme.choose(one);
        test.scheme.choose(other); // at once
        store.release();
        REQUIRE(test.settled());
        CHECK(test.titles().contains("item 25"));
        CHECK_FALSE(test.titles().contains("item 31"));
        CHECK(Looked(test).scrolled == 0);
        CHECK(eventually(isReady));
    }
    SECTION("the preview and the thumbnails")
    {
        Occupied store(*test.service);
        for (int row = 0; row < test.list().rowCount(); ++row) {
            if (test.list().at(row).type == EntryType::Image) {
                test.view()->setCurrentIndex(test.list().index(row));
                break;
            }
        }
        QTest::qWait(100);
        test.scheme.choose(one);
        test.scheme.choose(other);
        store.release();
        CHECK(eventually([&] { return test.child<PictureView>("picture")->hasPicture(); }));
        CHECK(eventually(isReady));
    }
    SECTION("nothing, but the window is hidden or minimised")
    {
        test.scheme.choose(one);
        test.window->showMinimized();
        test.scheme.choose(other);
        test.window->showFresh();
        REQUIRE(test.settled());
        CHECK(eventually(isReady));
        test.window->close();
        test.scheme.choose(one);
        test.window->showFresh();
        REQUIRE(test.settled());
        CHECK(eventually(isReady));
        const Look large(false, QApplication::font(), TextSize::Large);
        CHECK(test.search()->font().pixelSize() == large.font(15).pixelSize());
        CHECK(test.child("previewTitle")->font().pixelSize() == large.font(16).pixelSize());
    }
}

namespace {

// Everything of a main window in one appearance: pictures, and what is read aloud or in tool tips.
struct Shown {
    QString scene;
    QImage picture;
    QStringList words;
};

QList<Shown> scenesOf(const Files& files, const Appearance& wanted, bool isChangedLater)
{
    const bool isRussian = wanted.language != LanguageChoice::English;
    const Language wantedLanguage = isRussian ? Language::Russian : Language::English, otherLanguage = isRussian ? Language::English : Language::Russian;
    // As different from the wanted one as can be.
    const Appearance other{.theme = wanted.theme == Theme::Dark ? Theme::Light : Theme::Dark,
                           .textSize = wanted.textSize == TextSize::Large ? TextSize::Small : TextSize::Large,
                           .density = wanted.density == Density::Compact ? Density::Spacious : Density::Compact,
                           .hasRowDetails = !wanted.hasRowDetails};
    RecordingWindow test;
    test.settings.extension.holdMs = 10;
    test.timings.undoMs = 60'000;
    test.clock = [] { return noon; };
    test.scheme.choose(isChangedLater ? other : wanted);
    test.language = isChangedLater ? otherLanguage : wantedLanguage;
    prepare(test.file, [&](HistoryStore& store) {
        const FileDetails here = files.details("here.txt"), changed{files.uriOf(files.path("changed.txt")), false, 3, 1'000},
                          gone{files.uriOf(files.path("gone.txt")), false, 10, 1'000};
        const auto add = [&](NewEntry entry) {
            entry.copiedAtMs = noon.addSecs(-3'600).toMSecsSinceEpoch();
            entry.program = Program{"editor", "Editor"};
            REQUIRE(store.add(entry));
        };
        add(textCopy("first"));
        add(fileCopy({here}));
        add(fileCopy({gone}));
        add(fileCopy({here, gone, changed}));
        add(pictureCopy(pngOf({300, 200}), {300, 200}));
        add(pictureCopy("no picture", {300, 200}));
        add(formattedCopy("second", "<b>second</b><ul><li>item</li></ul>", 2));
    });
    test.open();
    test.connectRecorder();
    QList<Shown> result;
    const auto take = [&](const QString& scene, const std::function<QWidget*()>& what = {}) {
        if (isChangedLater) {
            test.scheme.choose(other);
            test.wording->setLanguage(otherLanguage);
            QTest::qWait(40);
            test.wording->setLanguage(wantedLanguage);
            test.scheme.choose(wanted);
        }
        test.window->resize(1'250, 900);
        test.window->findChild<QSplitter*>()->setSizes({600, 650});
        REQUIRE(eventually([&] { return test.window->isPreviewUpToDate() && test.window->contents().pictureCount() == 1; }));
        QTest::qWait(150);
        // Thumbnails in their new size, and what has become of the files.
        REQUIRE(eventually([&] { return !test.view()->isRestAwaited() && test.window->contents().isComplete(); }));
        const QWidget* shown = what ? what() : test.window.get();
        result << Shown{scene, const_cast<QWidget*>(shown)->grab().toImage(), wordsIn(*shown)};
    };
    take("a formatted text");
    take("the menu", [&] {
        test.click("menu");
        REQUIRE(eventually([] { return QApplication::activePopupWidget(); }));
        return QApplication::activePopupWidget();
    });
    QApplication::activePopupWidget()->close();
    test.recorder->send(handover::State{handover::RecorderState::NotWorking, "extension-version"});
    REQUIRE(eventually([&] { return test.child("extension")->isVisible(); }));
    take("a message");
    test.recorder->send(handover::State{handover::RecorderState::Recording, {}});
    REQUIRE(eventually([&] { return !test.child("extension")->isVisible(); }));
    test.press(Qt::Key_Delete);
    REQUIRE(eventually([&] { return test.child("undoOffer")->isVisible(); }));
    REQUIRE(eventually([&] { return test.child("pictureNote")->isVisible(); }));
    take("undo, and a picture that cannot be shown");
    test.press(Qt::Key_Down);
    REQUIRE(eventually([&] { return test.child<PictureView>("picture")->hasPicture(); }));
    take("a picture");
    const char* const states[][2] = {{"Не найдено: 1; Изменено: 1", "Not found: 1; Changed: 1"}, {"Файл не найден", "File not found"},
                                     {"✓ Файл на месте, после копирования не менялся", "✓ In place, not changed since copying"}};
    for (const auto& [russian, english] : states) {
        test.press(Qt::Key_Down);
        const QString state = QString::fromUtf8(isRussian ? russian : english);
        REQUIRE(eventually([&] { return test.child("fileState")->isVisible() && test.label("fileState") == state; }));
        take(state);
    }
    test.type("nothing like it");
    REQUIRE(test.settled());
    take("nothing found");
    return result;
}

} // namespace

TEST_CASE("Changed window equals a new one")
{
    const Files files;
    files.write("here.txt", "0123456789");
    files.write("changed.txt", "longer than before");
    QApplication::setCursorFlashTime(0);
    for (const Appearance& wanted : {Appearance{.theme = Theme::Dark, .language = LanguageChoice::English, .textSize = TextSize::Large, .density = Density::Compact, .hasRowDetails = false},
                                     Appearance{.theme = Theme::Light, .textSize = TextSize::Small, .density = Density::Compact},
                                     Appearance{.theme = Theme::Light}}) {
        const QList<Shown> right = scenesOf(files, wanted, false), these = scenesOf(files, wanted, true);
        REQUIRE(these.size() == right.size());
        for (qsizetype i = 0; i < these.size(); ++i) {
            INFO(said(wanted) << ": " << right[i].scene.toStdString());
            CHECK(these[i].words == right[i].words);
            CHECK(these[i].picture.size() == right[i].picture.size());
            CHECK(these[i].picture == right[i].picture);
        }
    }
}

TEST_CASE("Smallest window fits on the screen")
{
    const auto least = [](TextSize size, QSize room) { return leastWindowSize(Look(false, QApplication::font(), size), 800, 500, room); };
    QFont font = QApplication::font();
    const auto restore = qScopeGuard([before = font] { QApplication::setFont(before); });
    font.setPixelSize(15);
    QApplication::setFont(font);
    CHECK(least(TextSize::Normal, {1'920, 1'000}) == QSize(800, 500));
    CHECK(least(TextSize::Large, {1'920, 1'000}) == QSize(960, 600));
    CHECK(least(TextSize::Large, {900, 490}) == QSize(900, 490));

    WindowTest test;
    test.create();
    const QSize room = test.window->screen()->availableGeometry().size();
    CHECK(test.window->minimumWidth() <= room.width());
    CHECK(test.window->minimumHeight() < room.height()); // there is a title bar
    test.scheme.choose({.textSize = TextSize::Large});
    CHECK(test.window->minimumSize() == QSize(960, 600));
}

TEST_CASE("Lasting messages follow the language")
{
    RecordingWindow test;
    test.settings.extension.holdMs = 10;
    prepare(test.file, [](HistoryStore& store) {
        for (const char* text : {"first", "second", "third"})
            REQUIRE(store.add(textCopy(text)));
    });
    test.timings.undoMs = 60'000;
    test.open();
    test.connectRecorder();
    test.recorder->send(handover::State{handover::RecorderState::NotWorking, "extension-version"});
    REQUIRE(eventually([&] { return test.child("extension")->isVisible(); }));
    test.window->showSettingsSetAside("/home/me/clip.conf.kept");
    test.window->showUpdate(true);
    test.press(Qt::Key_Delete);
    test.press(Qt::Key_Delete);
    REQUIRE(eventually([&] { return test.label("undoOffer").contains("2"); }));
    auto* undo = test.child<QPushButton>("undoOfferButton");
    undo->setFocus(Qt::TabFocusReason);
    const QStringList messages{"extension", "settingsSetAside", "updated", "undoOffer"};
    QStringList russian;
    for (const QString& name : messages)
        russian << test.label(name.toLatin1().constData());
    for (const Language language : {Language::English, Language::Russian, Language::English}) {
        test.wording->setLanguage(language);
        REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
        INFO((language == Language::English ? "English" : "Russian"));
        CHECK(inWrongLanguage(saidIn(*test.window), language) == QStringList());
        for (qsizetype i = 0; i < messages.size(); ++i) {
            const QString now = test.label(messages[i].toLatin1().constData());
            CHECK(test.child(messages[i].toLatin1().constData())->isVisible());
            CHECK((now == russian[i]) == (language == Language::Russian));
        }
        CHECK(undo->accessibleName() + undo->text() == (language == Language::English ? "Undo" : "Отменить"));
        CHECK(undo->hasFocus());
    }
    undo->click();
    REQUIRE(eventually([&] { return test.list().rowCount() == 3; }));

    // While the window is hidden.
    test.window->close();
    test.wording->setLanguage(Language::Russian);
    test.window->showFresh();
    REQUIRE(test.settled());
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    CHECK(inWrongLanguage(saidIn(*test.window), Language::Russian) == QStringList());
    CHECK(test.label("count") == u"3 записи");
}

TEST_CASE("Language is changed while Clip runs")
{
    const HistoryFile file;
    prepare(file, [](HistoryStore& store) {
        for (const char* text : {"first", "second", "third"})
            REQUIRE(store.add(textCopy(text)));
    });
    const QTemporaryDir folder;
    Recording::Settings recording;
    recording.recorder = "/nonexistent";
    ClipApp clip(file.path(), Language::Russian, recording, folder.filePath("clip.conf"));
    REQUIRE(clip.start() == ClipApp::Start::Running);
    REQUIRE(eventually([&] { return clip.window().isPreviewUpToDate(); }));
    Settings& settings = clip.retention().settings();
    clip.openSettings({}, SettingsPage::Appearance);
    REQUIRE(clip.settingsWindow());
    const auto choose = [&](LanguageChoice language) {
        Appearance appearance = settings.appearance();
        appearance.language = language;
        settings.setAppearance(appearance);
        REQUIRE(eventually([&] { return clip.window().isPreviewUpToDate(); }));
    };
    for (const LanguageChoice choice : {LanguageChoice::English, LanguageChoice::Russian, LanguageChoice::English, LanguageChoice::System}) {
        choose(choice);
        const Language language = choice == LanguageChoice::English ? Language::English : Language::Russian;
        INFO((language == Language::English ? "English" : "Russian"));
        CHECK(inWrongLanguage(saidIn(clip.window()), language) == QStringList());
        CHECK(eventually([&] { return inWrongLanguage(saidIn(*clip.settingsWindow()), language) == QStringList(); }));
        CHECK(clip.settingsWindow()->findChild<QPushButton*>("language")->text()
              == (choice == LanguageChoice::System ? "Как в системе" : choice == LanguageChoice::English ? "English" : "Русский"));
        // Qt's own words, if the system has them.
        const QString cancel = QCoreApplication::translate("QPlatformTheme", "Cancel");
        CHECK((language == Language::Russian || cancel == u"Cancel"));
    }
}

namespace {

// Clip as after its start, on a history and a settings file of the test.
class RunningClip {
public:
    explicit RunningClip(const std::function<void(HistoryStore&)>& fill)
    {
        prepare(m_history, fill);
        begin();
    }
    void begin(ClipApp::Show show = ClipApp::Show::Window)
    {
        app.reset(); // the one before gives back the name on the bus
        Recording::Settings recording;
        recording.recorder = "/nonexistent";
        app = std::make_unique<ClipApp>(m_history.path(), Language::Russian, recording, m_folder.filePath("clip.conf"));
        REQUIRE(app->start(show) == ClipApp::Start::Running);
        REQUIRE(eventually([&] { return app->window().isUpToDate(); }));
    }
    template <class Change>
    void change(Change change)
    {
        Settings& settings = app->retention().settings();
        Appearance appearance = settings.appearance();
        change(appearance);
        settings.setAppearance(appearance);
    }
    QuickWindow* quick() const
    {
        for (QWidget* widget : QApplication::topLevelWidgets()) {
            if (auto* window = qobject_cast<QuickWindow*>(widget))
                return window;
        }
        FAIL("no small window");
        return nullptr;
    }
    QuickWindow* openQuick()
    {
        app->toggleQuick();
        REQUIRE(eventually([&] { return quick()->isVisible() && quick()->isUpToDate(); }));
        REQUIRE(QTest::qWaitForWindowActive(quick()));
        return quick();
    }

    std::unique_ptr<ClipApp> app;

private:
    HistoryFile m_history;
    QTemporaryDir m_folder;
};

const EntryView* rowsOf(const QuickWindow* window) { return window->findChild<EntryView*>("quickList"); }
const EntryList& listOf(const QuickWindow* window) { return *static_cast<const EntryList*>(rowsOf(window)->model()); }

} // namespace

TEST_CASE("Small window with 12 and 100 entries")
{
    RunningClip clip([](HistoryStore& store) {
        for (int i = 1; i <= 120; ++i) {
            const qint64 id = valueOf(store.add(textCopy(QString("text %1").arg(i))));
            if (i % 6 == 0)
                REQUIRE(store.setPinned(id, true));
        }
    });
    for (const auto& [number, words] : {std::pair(12, "12 записей"), std::pair(100, "100 записей"), std::pair(32, "32 записи")}) {
        clip.change([number](Appearance& appearance) { appearance.quickEntries = number; });
        QuickWindow* window = clip.openQuick();
        const EntryList& list = listOf(window);
        CHECK(list.rowCount() == number);
        for (int row = 0; row < 5; ++row)
            CHECK_FALSE(list.at(row).pinned);
        CHECK(list.at(5).pinned);
        CHECK(eventually([&] { return window->findChild<QLabel*>("quickCount")->text() == QString::fromUtf8(words); }));
        CHECK(rowsOf(window)->rowsInView().size() == 12);
        const QString tenth = list.at(9).title;
        QTest::keyClick(window->findChild<QLineEdit*>("quickSearch"), Qt::Key_0, Qt::AltModifier);
        CHECK(eventually([&] { return QApplication::clipboard()->text() == tenth; }));
        REQUIRE(eventually([&] { return !clip.quick()->isAtWork(); }));
    }
}

TEST_CASE("Setting changed while a paste is under way")
{
    PlayedNotifications notifications;
    PlayedPasteDesktop desktop;
    Paste paste(desktop, {.limitMs = 1'500, .againMs = 10});
    RunningClip clip([](HistoryStore& store) { REQUIRE(store.add(textCopy("first"))); });
    desktop.below = PlayedPasteDesktop::target();
    clip.app->window().close();
    clip.quick()->pasteWith(desktop, paste);
    const QPointer<QuickWindow> window = clip.openQuick();
    QTest::keyClick(window->findChild<QLineEdit*>("quickSearch"), Qt::Key_Return);
    // The keys are out, the entry is on the clipboard, and nobody has asked for it yet.
    REQUIRE(eventually([&] { return !desktop.sent.isEmpty() && !window->isVisible(); }));
    REQUIRE(paste.isBusy());
    clip.change([](Appearance& appearance) { appearance.language = LanguageChoice::English; });
    clip.change([](Appearance& appearance) { appearance.quickEntries = 12; });
    QTest::qWait(100);
    REQUIRE(window); // the paste still asks it about the keys
    CHECK(paste.isBusy());
    CHECK(eventually([&] { return !paste.isBusy(); }));
    CHECK(eventually([&] { return notifications.told.size() == 1; })); // that it has not arrived
    CHECK(desktop.sent.size() == 1);
    const QuickWindow* next = clip.openQuick();
    CHECK_FALSE(window);
    CHECK(inWrongLanguage(saidIn(*next), Language::English) == QStringList());
}

TEST_CASE("Setting changed during a choice")
{
    PlayedNotifications notifications;
    RunningClip clip([](HistoryStore& store) {
        for (const char* text : {"third", "second", "first"})
            REQUIRE(store.add(textCopy(text)));
    });
    const auto toEnglish = [](Appearance& appearance) { appearance.language = LanguageChoice::English; };
    clip.app->window().close();
    const QPointer<QuickWindow> window = clip.openQuick();
    auto* search = window->findChild<QLineEdit*>("quickSearch");
    Occupied store(clip.app->service());
    QTest::keyClick(search, Qt::Key_Return);
    SECTION("while the window waits for the entry")
    {
        QTest::qWait(1'500);
        clip.change(toEnglish);
        QTest::qWait(1'500);
        REQUIRE(window);
        store.release();
        CHECK(eventually([&] { return !notifications.told.isEmpty(); }));
        CHECK(notifications.told.size() == 1);
    }
    SECTION("after the window has closed")
    {
        window->close();
        clip.change(toEnglish);
        clip.change([](Appearance& appearance) { appearance.quickEntries = 12; });
        QTest::qWait(100);
        REQUIRE(window); // the copy still needs it
        store.release();
    }
    CHECK(eventually([] { return QApplication::clipboard()->text() == u"first"; }));
    REQUIRE(eventually([&] { return !window || !window->isAtWork(); }));
    const QuickWindow* next = clip.openQuick();
    CHECK_FALSE(window); // it has been made anew
    CHECK(inWrongLanguage(saidIn(*next), Language::English) == QStringList());
    CHECK(next->findChild<QLineEdit*>("quickSearch")->hasFocus());
}

namespace {

// How the main window looks each time it appears or is drawn.
class Appearing : public QObject {
public:
    Appearing() { qApp->installEventFilter(this); }
    ~Appearing() override { qApp->removeEventFilter(this); }
    QStringList seen; // each only once

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() == QEvent::Show || event->type() == QEvent::Paint) {
            if (const auto* window = qobject_cast<const MainWindow*>(watched)) {
                const auto* search = window->findChild<QLineEdit*>("search");
                const QString now = QStringList{QApplication::palette().color(QPalette::Window).name(), search->placeholderText(),
                                                QString::number(search->font().pixelSize()), QString::number(window->width())}.join(u' ');
                if (!seen.contains(now))
                    seen << now;
            }
        }
        return false;
    }
};

} // namespace

TEST_CASE("Appearance survives a restart")
{
    RunningClip clip([](HistoryStore& store) {
        for (int i = 1; i <= 40; ++i)
            REQUIRE(store.add(textCopy(QString("text %1").arg(i))));
    });
    const Appearance wanted{.theme = Theme::Dark, .language = LanguageChoice::English, .textSize = TextSize::Large, .density = Density::Compact,
                            .quickEntries = 12, .hasRowDetails = false, .hasPreview = false};
    clip.change([&](Appearance& appearance) { appearance = wanted; });
    clip.app->window().close();
    Appearing appearing;
    clip.begin();
    QTest::qWait(200);
    const MainWindow& window = clip.app->window();
    const Look look(true, QApplication::font(), TextSize::Large);
    CHECK(clip.app->retention().settings().appearance() == wanted);
    REQUIRE(appearing.seen.size() == 1);
    CHECK(appearing.seen.first() == QStringList{look.colours().win.name(), Wording(Language::English)(text::searchHistory), QString::number(look.font(15).pixelSize()),
                                                QString::number(window.width())}.join(u' '));
    CHECK(inWrongLanguage(saidIn(window), Language::English) == QStringList());
    CHECK_FALSE(window.findChild<PreviewPane*>()->isVisible());
    EntryDelegate expected(look);
    expected.setStyle({.density = Density::Compact, .hasDetails = false});
    CHECK(static_cast<const EntryDelegate*>(window.findChild<EntryView*>("list")->itemDelegate())->rowHeight() == expected.rowHeight());
    const QuickWindow* quick = clip.openQuick();
    CHECK(listOf(quick).rowCount() == 12);
    CHECK(inWrongLanguage(saidIn(*quick), Language::English) == QStringList());
    CHECK(quick->findChild<QLineEdit*>("quickSearch")->font().pixelSize() == look.font(15).pixelSize());
    clip.app->openSettings({}, SettingsPage::Appearance);
    const SettingsWindow* page = clip.app->settingsWindow();
    REQUIRE(page);
    CHECK(page->findChild<QRadioButton*>("themeDark")->isChecked());
    for (const auto& [name, choice] : {std::pair("language", "English"), std::pair("textSize", "Large"), std::pair("density", "Compact"), std::pair("quickEntries", "12")})
        CHECK(page->findChild<QPushButton*>(QLatin1StringView(name))->text() == QLatin1StringView(choice));
    for (const char* name : {"rowDetails", "showPreview"})
        CHECK_FALSE(page->findChild<Switch*>(QLatin1StringView(name))->isChecked());
    CHECK(inWrongLanguage(saidIn(*page), Language::English) == QStringList());
}
