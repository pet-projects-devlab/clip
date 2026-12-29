#include "quick_fixture.hpp"
#include "file_fixture.hpp"
#include "helpers.hpp"
#include "made_up_copies.hpp"
#include "pictures.hpp"
#include "played_gnome.hpp"
#include "played_paste.hpp"

#include <QClipboard>
#include <QMouseEvent>
#include <QScreen>
#include <QScrollBar>

#include <mutex>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

// Texts "name 1", "name 2", ... each newer than the one before.
void addTexts(HistoryStore& store, const QString& name, int count, bool pinned = false)
{
    for (int i = 1; i <= count; ++i) {
        const Result<qint64> id = store.add(textCopy(name + ' ' + QString::number(i), i * 1'000LL));
        REQUIRE(id);
        if (pinned)
            REQUIRE(store.setPinned(id.value(), true));
    }
}

// "name <from>" down to "name <to>"
QStringList named(const QString& name, int from, int to)
{
    QStringList result;
    for (int i = from; i >= to; --i)
        result << name + ' ' + QString::number(i);
    return result;
}

void damage(QuickTest& test)
{
    std::atomic<bool> isForgotten = false;
    test.service->occupy([&](HistoryStore* store) {
        StoreAccess::database(*store).exec("PRAGMA shrink_memory");
        isForgotten = true;
    });
    REQUIRE(eventually([&] { return isForgotten.load(); }));
    overwrite(test.file.path(), 4'096, QByteArray(bytesOf(test.file.path()).size() - 4'096, '\xff'));
}

// Which rows show a key: the widths of the drawn frames are looked at, not the letters.
QList<int> rowsWithKeys(const QuickTest& test)
{
    const QImage image = test.rows()->viewport()->grab().toImage();
    const Look look(false, QApplication::font());
    QList<int> result;
    for (const int row : test.rows()->rowsInView()) {
        const QRect area = test.rows()->visualRect(test.listed().index(row));
        const int x = area.right() - look.px(6) - look.px(14) - look.px(23);
        // The upper edge of the frame has the colour of lines.
        const int y = area.center().y() - look.px(10);
        bool isLine = false;
        for (int near = y - 1; near <= y + 2; ++near)
            isLine = isLine || image.pixelColor(x, near) == coloursOf(false).line;
        if (isLine)
            result << row;
    }
    return result;
}

qsizetype keysDrawn(const QuickTest& test) { return rowsWithKeys(test).size(); }

// In a folder of the build, to be looked at.
void keepPicture(QuickTest& test, const QString& name)
{
    QTest::qWait(150);
    test.quick->grab().save("quick-" + name + ".png");
}

} // namespace

TEST_CASE("List ends at its number")
{
    const int pinned = GENERATE(3, 30);
    QuickTest test;
    prepare(test.file, [&](HistoryStore& store) {
        addTexts(store, "pinned", pinned, true);
        addTexts(store, "other", 40);
    });
    test.begin();
    test.show();
    const QStringList expected = pinned == 3 ? named("other", 40, 36) + named("pinned", 3, 1) + named("other", 35, 12)
                                             : named("other", 40, 36) + named("pinned", 30, 4);
    CHECK(test.quickTitles() == expected);
    CHECK(test.quickTitles().size() == 32);
    CHECK(test.number() == u"32 записи");
}

TEST_CASE("Only whole rows")
{
    QuickTest test;
    const Files files;
    prepare(test.file, [&](HistoryStore& store) {
        for (int i = 0; i < 8; ++i) {
            REQUIRE(store.add(textCopy(QString("text %1").arg(i))));
            REQUIRE(store.add(pictureCopy(pngOf({100 + i, 50}), {100 + i, 50})));
            REQUIRE(store.add(fileCopy({files.made(QString("%1.txt").arg(i))})));
            REQUIRE(store.add(fileCopy({files.made(QString("a%1.txt").arg(i)), files.made("b.pdf")})));
        }
    });
    test.begin();
    test.show();
    REQUIRE(test.listed().rowCount() == 32);
    const QSize size = test.quick->size();
    const auto check = [&](int first) {
        INFO("first row " << first);
        const QList<int> rows = test.rows()->rowsInView();
        REQUIRE(rows.size() == 12);
        CHECK(rows.first() == first);
        const QRect top = test.rows()->visualRect(test.listed().index(rows.first()));
        CHECK(top.top() == 0);
        for (const int row : rows)
            CHECK(test.rows()->visualRect(test.listed().index(row)).height() == top.height());
        CHECK(test.rows()->visualRect(test.listed().index(rows.last())).bottom() == test.rows()->viewport()->height() - 1);
    };
    check(0);
    // The wheel, also in small steps as from a touchpad.
    const auto wheel = [&](int delta) {
        const QPointF place(50, 50);
        QWheelEvent event(place, test.rows()->viewport()->mapToGlobal(place), {}, {0, delta}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(test.rows()->viewport(), &event);
    };
    auto* bar = test.part<QScrollBar>("quickScroll");
    REQUIRE(bar->isVisible());
    wheel(-120);
    CHECK(bar->value() > 0);
    check(bar->value());
    for (int i = 0; i < 9; ++i) {
        wheel(-50);
        check(bar->value());
    }
    // The bar.
    for (const int value : {bar->maximum(), 7, 0}) {
        bar->setValue(value);
        check(value);
    }
    CHECK(bar->maximum() == 20);
    // The keys.
    for (int row = 1; row < 32; ++row) {
        test.hit(Qt::Key_Down);
        CHECK(test.selectedRow() == row);
        check(std::max(0, row - 11));
    }
    test.hit(Qt::Key_Down);
    CHECK(test.selectedRow() == 31);
    test.hit(Qt::Key_PageUp);
    CHECK(test.selectedRow() < 25);
    check(bar->value());
    test.hit(Qt::Key_PageUp);
    test.hit(Qt::Key_PageUp);
    CHECK(test.selectedRow() == 0);
    check(0);
    test.quick->close();

    prepare(test.file, [](HistoryStore& store) {
        const auto page = valueOf(store.page({}, 100));
        QList<qint64> ids;
        for (const EntrySummary& entry : page.sliced(3))
            ids << entry.id;
        REQUIRE(store.remove(ids));
    });
    test.show();
    REQUIRE(test.listed().rowCount() == 3);
    CHECK(test.quick->size() == size);
    CHECK_FALSE(bar->isVisible());
}

TEST_CASE("Fewer rows on a low screen")
{
    const int others = 108 + 2 * 16;
    for (const auto& [height, rows] : {std::pair(2'160, 12), {800, 12}, {768, 12}, {743, 12}, {742, 11}, {720, 11}, {540, 7}, {480, 6}, {100, 1}}) {
        INFO(height);
        CHECK(visibleRows(height, 44, others) == rows);
    }
    // A large font on a small screen: the window still fits.
    const QFont before = QApplication::font();
    QFont large = before;
    large.setPixelSize(30);
    QApplication::setFont(large);
    QuickTest test;
    prepare(test.file, [](HistoryStore& store) { addTexts(store, "text", 40); });
    test.begin();
    test.quick->setScreenSize({800, 480});
    test.show();
    keepPicture(test, "low-large-font");
    CHECK(test.quick->width() <= 800);
    CHECK(test.quick->height() <= 480);
    const QList<int> rows = test.rows()->rowsInView();
    CHECK(rows.size() >= 1);
    CHECK(test.rows()->visualRect(test.listed().index(rows.last())).bottom() == test.rows()->viewport()->height() - 1);
    QApplication::setFont(before);
}

TEST_CASE("Search finds more than the list shows")
{
    QuickTest test;
    prepare(test.file, [](HistoryStore& store) {
        REQUIRE(store.add(textCopy("самая старая находка")));
        for (int i = 2; i <= 1'000; ++i)
            REQUIRE(store.add(textCopy((i > 960 ? "акт " : i % 6 == 0 && i <= 888 ? "отчёт " : "запись ") + QString::number(i))));
    });
    test.begin();
    test.show();
    CHECK(test.number() == u"32 записи");
    test.typeWord("отчёт");
    REQUIRE(test.isSettled());
    CHECK(test.listed().rowCount() == 32);
    CHECK(eventually([&] { return test.number() == u"32 из 148"; }));
    test.part<QLineEdit>("quickSearch")->clear();
    test.typeWord("находка");
    REQUIRE(test.isSettled());
    CHECK(test.quickTitles() == QStringList{"самая старая находка"});
    CHECK_FALSE(test.part("quickScroll")->isVisible());
    CHECK(test.number() == u"1 запись");
    // More than the list shows, but not more than one page of the store.
    test.part<QLineEdit>("quickSearch")->clear();
    test.typeWord("акт");
    REQUIRE(test.isSettled());
    CHECK(test.number() == u"32 из 40");
}

TEST_CASE("Pictures and files in the small window")
{
    std::mutex mutex;
    QList<int> decoded;
    QuickTest test;
    test.outside.decode = [&](QImageReader& reader) {
        {
            const std::scoped_lock lock(mutex);
            decoded << reader.size().width();
        }
        return decodePicture(reader);
    };
    const Files files;
    prepare(test.file, [&](HistoryStore& store) {
        for (int i = 0; i < 28; ++i)
            REQUIRE(store.add(pictureCopy(pngOf({300 + i, 200}), {300 + i, 200})));
        REQUIRE(store.add(formattedCopy("Срок поставки", "<b>Срок</b> поставки")));
        REQUIRE(store.add(fileCopy({files.made("Смета.docx"), files.made("План.pdf"), files.made("Акт.pdf")})));
        REQUIRE(store.add(fileCopy({files.made("Договор.docx")})));
        REQUIRE(store.add(pictureCopy(pngOf({540, 360}), {540, 360})));
    });
    test.begin();
    test.show();
    const auto details = [&](int row) { return test.listed().index(row).data(EntryList::DetailsRole).toString(); };
    CHECK(details(0).endsWith(u"· Источник неизвестен"));
    CHECK(details(1).endsWith(u"· документ Word"));
    CHECK(test.listed().index(2).data(Qt::DisplayRole).toString().startsWith(u"3 файла: "));
    CHECK(details(2).endsWith(u"· Источник неизвестен"));
    CHECK(details(3).endsWith(u"· текст с оформлением"));

    const auto complete = [&] {
        return std::ranges::all_of(test.rows()->rowsInView(), [&](int row) {
            return test.listed().at(row).type != EntryType::Image || test.listed().picture(row);
        });
    };
    REQUIRE(eventually(complete));
    const Look look(false, QApplication::font());
    const QSize box = QSize(look.px(56) - 2, look.px(38) - 2);
    CHECK(test.listed().picture(0)->size() == QSize(540, 360).scaled(box * test.rows()->devicePixelRatioF(), Qt::KeepAspectRatio));
    // Whole in its row, not cut and not enlarged.
    const QImage image = test.rows()->viewport()->grab().toImage();
    const QRect row = test.rows()->visualRect(test.listed().index(0));
    QRect red;
    for (int y = row.top(); y <= row.bottom(); ++y) {
        for (int x = row.left(); x <= row.right(); ++x) {
            if (image.pixelColor(x, y) == QColor(Qt::red))
                red |= QRect(x, y, 1, 1);
        }
    }
    CHECK(red.size() == test.listed().picture(0)->size());

    // To the end and back.
    auto* bar = test.part<QScrollBar>("quickScroll");
    for (const int value : {10, 20, 10, 0}) {
        bar->setValue(value);
        QTest::qWait(200);
        REQUIRE(eventually(complete));
    }
    const std::scoped_lock lock(mutex);
    CHECK(decoded.size() == 29);
    CHECK(QSet<int>(decoded.begin(), decoded.end()).size() == 29);
}

TEST_CASE("Search in the small window")
{
    QuickTest test;
    prepare(test.file, [](HistoryStore& store) {
        addTexts(store, "Договор важный", 2, true);
        addTexts(store, "запись", 5);
        addTexts(store, "договор", 7);
        addTexts(store, "прочее", 6);
    });
    test.begin();
    test.show();
    test.typeWord("договор");
    REQUIRE(test.isSettled());
    CHECK(test.quickTitles() == named("договор", 7, 3) + named("Договор важный", 2, 1) + named("договор", 2, 1));
    CHECK(test.number() == u"9 записей");
    CHECK(test.selectedRow() == 0);
    CHECK(test.listed().words() == u"договор");
    const QImage image = test.rows()->viewport()->grab().toImage();
    int marked = 0;
    for (int x = 0; x < image.width(); ++x)
        for (int y = 0; y < image.height(); ++y)
            marked += image.pixelColor(x, y) == coloursOf(false).mark ? 1 : 0;
    CHECK(marked > 500);
    // Esc closes at once, also with a search.
    test.hit(Qt::Key_Escape);
    CHECK_FALSE(test.quick->isVisible());
}

TEST_CASE("Small window opens fresh")
{
    QuickTest test;
    prepare(test.file, [](HistoryStore& store) { addTexts(store, "text", 40); });
    test.begin();
    test.show();
    test.typeWord("text");
    REQUIRE(test.isSettled());
    for (int i = 0; i < 20; ++i)
        test.hit(Qt::Key_Down);
    CHECK(test.selectedRow() == 20);
    test.quick->close();
    CHECK(test.listed().rowCount() == 0); // nothing of the history stays behind
    test.show();
    CHECK(test.field().isEmpty());
    CHECK(test.selectedRow() == 0);
    CHECK(test.rows()->rowsInView().value(0) == 0);
    CHECK(QApplication::focusWidget() == test.part("quickSearch"));
    CHECK(test.quickTitles() == named("text", 40, 9));
}

TEST_CASE("Nothing to choose")
{
    QuickTest test;
    QString expected;
    SECTION("an empty history")
    {
        test.begin();
        test.show();
        expected = "История пуста";
    }
    SECTION("a search without a match")
    {
        prepare(test.file, [](HistoryStore& store) { addTexts(store, "text", 3); });
        test.begin();
        test.show();
        test.typeWord("нет такого");
        REQUIRE(test.isSettled());
        CHECK(test.number().isEmpty());
        keepPicture(test, "nothing-found");
        expected = "Ничего не найдено";
    }
    SECTION("a history that cannot be opened, and then can")
    {
        prepare(test.file, [](HistoryStore& store) { addTexts(store, "text", 3); });
        setMode(test.file.folder(), 0);
        test.begin();
        test.quick->open();
        REQUIRE(eventually([&] { return !test.said("quickMessage").isEmpty(); }));
        CHECK(test.said("quickMessage").startsWith(u"Нет доступа к файлу "));
        test.hit(Qt::Key_Return);
        CHECK(test.quick->isVisible());
        setMode(test.file.folder(), 0700);
        // It opens by itself, and the old Enter does not count for the list that comes then.
        test.service->open(test.quick.get(), {});
        REQUIRE(eventually([&] { return test.quickTitles() == named("text", 3, 1); }));
        QTest::qWait(100);
        CHECK(test.chosen.isEmpty());
        CHECK(test.quick->isVisible());
        test.quick->close();
        test.show();
        CHECK(test.quickTitles() == named("text", 3, 1));
        CHECK(test.said("quickMessage").isEmpty());
        return;
    }
    CHECK(test.said("quickMessage") == expected);
    test.hit(Qt::Key_Return);
    test.hit(Qt::Key_1, Qt::AltModifier);
    QTest::qWait(100);
    CHECK(test.chosen.isEmpty());
    CHECK(test.quick->isVisible());
}

TEST_CASE("Digits follow the visible rows")
{
    QuickTest test;
    prepare(test.file, [](HistoryStore& store) { addTexts(store, "text", 40); });
    test.begin();
    test.show();
    CHECK(keysDrawn(test) == 10);
    const auto scroll = [&] { test.part<QScrollBar>("quickScroll")->setValue(4); };
    scroll();
    CHECK(test.rows()->rowsInView().value(0) == 4);
    CHECK(rowsWithKeys(test) == QList<int>{4, 5, 6, 7, 8, 9, 10, 11, 12, 13});
    keepPicture(test, "scrolled");
    test.hit(Qt::Key_2, Qt::AltModifier);
    CHECK(test.takeChosen() == named("text", 35, 35)); // the sixth
    test.quick->close();
    test.show();
    scroll();
    test.hit(Qt::Key_0, Qt::AltModifier | Qt::ShiftModifier);
    CHECK(test.takeChosen() == QStringList{"text 27 plain"}); // the fourteenth
    test.quick->close();

    // A digit without a row.
    test.show();
    test.typeWord("text 39");
    REQUIRE(test.isSettled());
    REQUIRE(test.listed().rowCount() == 1);
    CHECK(keysDrawn(test) == 1);
    test.hit(Qt::Key_2, Qt::AltModifier);
    CHECK(test.chosen.isEmpty());
    // With Shift the key has another sign on it, and its place counts.
    QKeyEvent press(QEvent::KeyPress, Qt::Key_Exclam, Qt::AltModifier | Qt::ShiftModifier, 10, 0, 0, QStringLiteral("!"));
    QApplication::sendEvent(test.part("quickSearch"), &press);
    CHECK(test.takeChosen() == QStringList{"text 39 plain"});
}

TEST_CASE("Chosen before the result")
{
    QuickTest test;
    prepare(test.file, [](HistoryStore& store) {
        addTexts(store, "договор", 12);
        addTexts(store, "прочее", 20);
    });
    test.begin();
    test.show();
    const auto afterSearch = [&](auto action) {
        Occupied busy(*test.service);
        test.typeWord("договор");
        action();
        CHECK(test.chosen.isEmpty());
        CHECK(keysDrawn(test) == 0);
        QTest::qWait(200);
        CHECK(test.chosen.isEmpty());
        busy.release();
        REQUIRE(test.isSettled());
        QTest::qWait(50);
    };
    SECTION("Enter")
    {
        afterSearch([&] { test.hit(Qt::Key_Return); });
        CHECK(test.takeChosen() == QStringList{"договор 12"});
    }
    SECTION("Enter, held for long")
    {
        afterSearch([&] {
            for (const bool isRepeat : {false, true, true}) {
                QKeyEvent press(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, 36, 0, 0, {}, isRepeat);
                QApplication::sendEvent(test.part("quickSearch"), &press);
            }
        });
        CHECK(test.takeChosen() == QStringList{"договор 12"});
    }
    SECTION("a digit")
    {
        afterSearch([&] { test.hit(Qt::Key_2, Qt::AltModifier); });
        CHECK(test.takeChosen() == QStringList{"договор 11"});
    }
    SECTION("the arrows count for the new list too")
    {
        test.hit(Qt::Key_Down);
        afterSearch([&] { test.hit(Qt::Key_Down); test.hit(Qt::Key_Down); test.hit(Qt::Key_Return, Qt::ShiftModifier); });
        CHECK(test.takeChosen() == QStringList{"договор 10 plain"});
    }
    SECTION("typing on drops the choice")
    {
        afterSearch([&] { test.hit(Qt::Key_Return); test.typeWord(" 1"); });
        CHECK(test.chosen.isEmpty());
        CHECK(test.quickTitles().first() == u"договор 12");
    }
    SECTION("before the first list")
    {
        test.quick->close();
        Occupied busy(*test.service);
        test.quick->open();
        REQUIRE(QTest::qWaitForWindowActive(test.quick.get()));
        test.hit(Qt::Key_Return);
        CHECK(test.chosen.isEmpty());
        busy.release();
        REQUIRE(eventually([&] { return !test.chosen.isEmpty(); }));
        CHECK(test.takeChosen() == QStringList{"прочее 20"});
    }
}

TEST_CASE("Copy saved just after opening")
{
    QuickTest test;
    prepare(test.file, [](HistoryStore& store) { addTexts(store, "text", 40); });
    SECTION("the history is open")
    {
        test.begin();
        test.connectRecorder();
        Occupied busy(*test.service);
        test.copy("just copied");
        test.quick->open();
        busy.release();
    }
    SECTION("the history is not open yet, as right after the login")
    {
        test.build();
        test.connectRecorder();
        test.quick->open();
        CHECK(test.said("quickMessage").isEmpty());
        test.copy("just copied");
        test.window->openHistory();
    }
    CHECK(eventually([&] { return test.quickTitles().value(0) == u"just copied"; }, 1'000));
    CHECK(test.selectedRow() == 0);
    CHECK(test.quickTitles().size() == 32);
    // Once more, now that the list is there.
    test.copy("and another");
    CHECK(eventually([&] { return test.quickTitles().value(0) == u"and another"; }, 1'000));
    CHECK(test.quickTitles().size() == 32);
    CHECK(test.selectedRow() == 0);
}

TEST_CASE("Copy during the choice")
{
    QuickTest test;
    prepare(test.file, [](HistoryStore& store) { addTexts(store, "text", 40); });
    test.begin();
    test.connectRecorder();
    test.show();
    const QStringList before = test.quickTitles();
    QSignalSpy saved(test.recording.get(), &Recording::saved);
    SECTION("the selection was moved")
    {
        test.hit(Qt::Key_Down);
        test.copy("new");
        REQUIRE(eventually([&] { return !saved.isEmpty(); }));
        QTest::qWait(400);
        CHECK(test.quickTitles() == before);
        test.hit(Qt::Key_Return);
        CHECK(test.takeChosen() == QStringList{"text 39"});
    }
    SECTION("only Alt is down, for the digit that follows")
    {
        QTest::keyPress(test.part("quickSearch"), Qt::Key_Alt);
        test.copy("new");
        REQUIRE(eventually([&] { return !saved.isEmpty(); }));
        QTest::qWait(400);
        CHECK(test.quickTitles() == before);
        test.hit(Qt::Key_2, Qt::AltModifier);
        CHECK(test.takeChosen() == QStringList{"text 39"});
    }
    SECTION("the mouse button is down on a row, and is released elsewhere")
    {
        QTest::mousePress(test.rows()->viewport(), Qt::LeftButton, {}, test.middleOf(3));
        test.copy("new");
        REQUIRE(eventually([&] { return !saved.isEmpty(); }));
        QTest::qWait(400);
        CHECK(test.quickTitles() == before);
        QTest::mouseRelease(test.rows()->viewport(), Qt::LeftButton, {}, test.middleOf(6));
        CHECK(test.chosen.isEmpty());
        CHECK(test.quickTitles().value(test.selectedRow()) != u"new");
    }
    SECTION("the list was scrolled")
    {
        test.part<QScrollBar>("quickScroll")->setValue(5);
        test.copy("new");
        REQUIRE(eventually([&] { return !saved.isEmpty(); }));
        QTest::qWait(400);
        CHECK(test.quickTitles() == before);
        CHECK(test.rows()->rowsInView().value(0) == 5);
    }
    SECTION("a click chooses what was clicked")
    {
        const bool plain = GENERATE(false, true);
        QTest::mouseClick(test.rows()->viewport(), Qt::LeftButton, plain ? Qt::ShiftModifier : Qt::NoModifier, test.middleOf(3));
        CHECK(test.takeChosen() == QStringList{plain ? "text 37 plain" : "text 37"});
    }
}

TEST_CASE("Small window follows a deletion")
{
    QuickTest test;
    prepare(test.file, [](HistoryStore& store) {
        for (int i = 1; i <= 40; ++i)
            REQUIRE(store.add(textCopy(QString("text %1").arg(i), i)));
    });
    test.begin();
    test.show();
    // Hides the entry with this number, as a limit does it.
    const auto hide = [&](int number) {
        HistoryStore::Range range;
        range.fromMs = number;
        range.toMs = number + 1;
        test.service->clear(range, test.window.get(), {});
        CHECK(eventually([&] { return !test.quickTitles().contains(QString("text %1").arg(number)) && test.quick->isUpToDate(); }, 2'000));
    };
    SECTION("before the user has begun to choose")
    {
        hide(40);
        CHECK(test.selectedRow() == 0);
        CHECK(test.quickTitles().value(0) == u"text 39");
        CHECK(test.quickTitles().size() == 32);
    }
    SECTION("the chosen place stays")
    {
        test.part<QScrollBar>("quickScroll")->setValue(5);
        for (int i = 0; i < 8; ++i)
            test.hit(Qt::Key_Down);
        const QString selected = test.quickTitles().value(test.selectedRow());
        const int inView = test.selectedRow() - test.rows()->rowsInView().value(0);
        hide(39); // above everything in view
        CHECK(test.quickTitles().value(test.selectedRow()) == selected);
        CHECK(test.selectedRow() - test.rows()->rowsInView().value(0) == inView);
    }
    SECTION("the selected entry itself")
    {
        test.hit(Qt::Key_Down);
        test.hit(Qt::Key_Down);
        hide(38);
        CHECK(test.quickTitles().value(test.selectedRow()) == u"text 37");
        test.hit(Qt::Key_Return);
        CHECK(test.takeChosen() == QStringList{"text 37"});
    }
}

TEST_CASE("Choice does not reach the history after everything was deleted")
{
    QuickTest test;
    prepare(test.file, [](HistoryStore& store) { addTexts(store, "text", 3); });
    test.begin();
    QApplication::clipboard()->setText("before");
    {
        Occupied busy(*test.service);
        test.service->startEmpty(test.window.get(), {});
        test.service->add(textCopy("new"), nullptr, {}); // has the number of an old entry
        test.quick->open();
        REQUIRE(QTest::qWaitForWindowActive(test.quick.get()));
        test.hit(Qt::Key_Return); // waits for the list
        busy.release();
    }
    CHECK(eventually([&] { return test.quickTitles() == QStringList{"new"} && test.quick->isUpToDate(); }));
    QTest::qWait(200);
    CHECK(test.chosen.isEmpty());
    CHECK(QApplication::clipboard()->text() == u"before");
}

TEST_CASE("History replaced while the window is open")
{
    QuickTest test;
    test.settings.replaceMs = 2'000;
    prepare(test.file, [](HistoryStore& store) {
        for (int i = 0; i < 30; ++i)
            REQUIRE(store.add(textCopy(QString("entry %1 ").arg(i) + QString(20'000, u'x'))));
    });
    test.begin();
    test.connectRecorder();
    test.show();
    REQUIRE(test.listed().rowCount() == 30);
    const qint64 shown = test.listed().at(29).id;
    test.hit(Qt::Key_End, Qt::ControlModifier); // some key, so that the list stands still
    damage(test);
    test.copy("first of the new history");
    REQUIRE(eventually([&] { return test.recording->trouble() == StoreError::Damaged; }));
    CHECK(test.listed().rowCount() == 30);
    // A choice whose number the new history has as well.
    test.hit(Qt::Key_End);
    for (int i = 0; i < 29; ++i)
        test.hit(Qt::Key_Down);
    REQUIRE(test.listed().at(test.selectedRow()).id == shown);
    QApplication::clipboard()->setText("before");
    {
        Occupied busy(*test.service);
        QTest::qWait(2'200); // the replacement waits in the store's queue
        test.hit(Qt::Key_Return);
        busy.release();
    }
    CHECK(eventually([&] { return test.quickTitles() == QStringList{"first of the new history"}; }));
    CHECK(eventually([&] { return test.said("quickFailure") == u"Не удалось скопировать: записи больше нет"; }));
    CHECK(QApplication::clipboard()->text() == u"before");
    CHECK(test.quick->isVisible());
}

TEST_CASE("Both windows search")
{
    QuickTest test;
    prepare(test.file, [](HistoryStore& store) {
        addTexts(store, "договор", 7);
        addTexts(store, "отчёт", 5);
    });
    test.begin();
    test.window->showFresh();
    REQUIRE(test.settled());
    Occupied busy(*test.service);
    test.type("договор");
    QTest::qWait(250); // asked for
    test.quick->open();
    test.typeWord("отчёт");
    QTest::qWait(250);
    SECTION("the small one stays open")
    {
        busy.release();
        REQUIRE(test.isSettled());
        CHECK(test.quickTitles() == named("отчёт", 5, 1));
    }
    SECTION("the small one is closed before the results")
    {
        test.quick->close();
        busy.release();
    }
    REQUIRE(test.settled());
    CHECK(test.titles() == named("договор", 7, 1));
    CHECK(eventually([&] { return test.label("count") == u"Найдено 7 из 12"; }));
}

TEST_CASE("Entry is chosen by each way")
{
    QuickTest test;
    prepare(test.file, [](HistoryStore& store) {
        for (int i = 1; i <= 8; ++i)
            REQUIRE(store.add(formattedCopy(QString("entry %1").arg(i), QString("<b>entry %1</b>").arg(i).toUtf8(), i * 1'000)));
    });
    test.begin();
    test.show();
    const QString way = GENERATE("Down and Enter", "Alt+3", "a click");
    INFO(way.toStdString());
    if (way == u"Alt+3") {
        test.hit(Qt::Key_3, Qt::AltModifier);
    } else if (way == u"a click") {
        QTest::mouseClick(test.rows()->viewport(), Qt::LeftButton, Qt::NoModifier, test.middleOf(2));
    } else {
        test.hit(Qt::Key_Down);
        test.hit(Qt::Key_Down);
        test.hit(Qt::Key_Return);
    }
    REQUIRE(eventually([&] { return !test.quick->isVisible(); }));
    const auto found = pasted();
    CHECK(found.value("text/plain") == "entry 6");
    CHECK(found.value("text/html") == "<b>entry 6</b>");
}

TEST_CASE("Small window says what Enter does")
{
    struct Case { std::optional<Target> below; PasteDesktop::Access access; bool pastes; };
    Target ownCommand = PlayedPasteDesktop::target("xterm");
    ownCommand.canPaste = false;
    PlayedPaste played;
    QuickTest test;
    test.language = GENERATE(Language::Russian, Language::English);
    const bool isRussian = test.language == Language::Russian;
    test.scheme.set(isRussian ? Qt::ColorScheme::Light : Qt::ColorScheme::Dark);
    prepare(test.file, [](HistoryStore& store) { addTexts(store, "text", 5); });
    test.begin();
    const QString copies = isRussian ? "копировать" : "copy", pastes = isRussian ? "вставить" : "paste";
    test.show();
    CHECK(test.said("quickEnter") == copies); // nobody can paste
    test.quick->close();
    test.quick->pasteWith(played.desktop, played.paste);
    using Access = PasteDesktop::Access;
    for (const Case& c : {Case{PlayedPasteDesktop::target(), Access::Ready, true}, Case{std::nullopt, Access::Ready, false},
                          Case{ownCommand, Access::Ready, false}, Case{PlayedPasteDesktop::target(), Access::Refused, false},
                          Case{PlayedPasteDesktop::target(), Access::None, false}, Case{PlayedPasteDesktop::target(), Access::Ready, true}}) {
        played.desktop.below = c.below;
        played.desktop.where = c.access;
        test.show();
        CHECK(test.said("quickEnter") == (c.pastes ? pastes : copies));
        keepPicture(test, QString(c.pastes ? "enter-pastes-" : "enter-copies-") + (isRussian ? "light" : "dark"));
        test.quick->close();
    }
}

TEST_CASE("Late request withdraws the notification")
{
    PlayedNotifications notifications;
    PlayedPaste played;
    played.desktop.below = PlayedPasteDesktop::target();
    QuickTest test;
    prepare(test.file, [](HistoryStore& store) { addTexts(store, "text", 5); });
    test.begin();
    test.quick->pasteWith(played.desktop, played.paste);
    test.show();
    test.hit(Qt::Key_Return);
    REQUIRE(eventually([&] { return notifications.told.size() == 1; })); // the program below does not ask
    CHECK(notifications.told.first().title == u"Скопировано. Нажмите Ctrl+V");
    CHECK(played.desktop.sent == QStringList{"Редактор"});
    CHECK(notifications.withdrawn.isEmpty());
    SECTION("the program asks after all")
    {
        CHECK(pasted().value("text/plain") == "text 5");
        CHECK(eventually([&] { return notifications.withdrawn == QList<uint>{1}; }));
    }
    SECTION("something else has been told since")
    {
        played.desktop.below.reset();
        test.show();
        test.hit(Qt::Key_Return);
        REQUIRE(eventually([&] { return notifications.told.size() == 2; }));
        CHECK(pasted().value("text/plain") == "text 5");
        QTest::qWait(100);
        CHECK(notifications.withdrawn.isEmpty());
    }
}

TEST_CASE("Withdrawn before the answer")
{
    PlayedNotifications notifications;
    CopyNotification notification;
    notification.withdraw(); // there is none
    notification.show("one");
    notification.withdraw(); // its number is not known yet
    notification.show("two");
    REQUIRE(eventually([&] { return notifications.told.size() == 2 && !notifications.withdrawn.isEmpty(); }));
    QTest::qWait(100);
    CHECK(notifications.withdrawn == QList<uint>{1});
    notification.withdraw();
    notification.withdraw();
    CHECK(eventually([&] { return notifications.withdrawn == QList<uint>{1, 2}; }));
    notification.show("three");
    REQUIRE(eventually([&] { return notifications.told.size() == 3; }));
    CHECK(notifications.told.last().replaced == 0);
    CHECK(notifications.withdrawn.size() == 2);
}

TEST_CASE("Copied and told")
{
    PlayedNotifications notifications;
    PlayedPaste played; // without a program below
    QuickTest test;
    const NewEntry copy = formattedCopy("Договор", "<b>Договор</b>\xff\xfe end");
    prepare(test.file, [&](HistoryStore& store) {
        addTexts(store, "older", 3);
        REQUIRE(store.add(copy));
    });
    test.begin();
    test.quick->pasteWith(played.desktop, played.paste);
    test.connectRecorder();
    test.show();
    const QStringList before = test.quickTitles();
    test.hit(Qt::Key_Return);
    CHECK(test.quick->isBusy());
    REQUIRE(eventually([&] { return !test.quick->isVisible(); }));
    CHECK_FALSE(test.quick->isBusy());
    const auto found = pasted();
    for (const Format& format : copy.formats)
        CHECK(found.value(QString::fromLatin1(format.name)) == format.data);
    CHECK(found.value("application/x-clip-entry") == "1");
    REQUIRE(eventually([&] { return !notifications.told.isEmpty(); }));
    const PlayedNotifications::Told told = notifications.told.first();
    CHECK(told.title == u"Скопировано. Нажмите Ctrl+V");
    CHECK(told.text.isEmpty());
    CHECK(told.actions.isEmpty());
    CHECK(told.hints.value("transient").toBool());
    CHECK(told.hints.value("urgency").toInt() == 0);
    CHECK(told.hints.value("desktop-entry").toString() == u"org.clip.Clip");
    CHECK(told.replaced == 0);
    CHECK(played.desktop.sent.isEmpty());

    // The next one takes its place.
    test.show();
    CHECK(test.quickTitles() == before);
    test.hit(Qt::Key_2, Qt::AltModifier);
    REQUIRE(eventually([&] { return notifications.told.size() == 2; }));
    CHECK(notifications.told.last().replaced == 1);
    QTest::qWait(100);
    CHECK(notifications.told.size() == 2);
}

TEST_CASE("Chosen without formatting")
{
    PlayedNotifications notifications;
    QuickTest test;
    prepare(test.file, [](HistoryStore& store) {
        NewEntry onlyRtf;
        onlyRtf.formats = {{"text/rtf", "{\\rtf1 x}"}};
        REQUIRE(store.add(onlyRtf));
        REQUIRE(store.add(formattedCopy("Договор", "<b>Договор</b>")));
    });
    test.begin();
    test.show();
    test.hit(Qt::Key_Return, Qt::ShiftModifier);
    REQUIRE(eventually([&] { return !test.quick->isVisible(); }));
    auto found = pasted();
    CHECK(found.value("text/plain") == "Договор");
    CHECK_FALSE(found.contains("text/html"));
    CHECK(found.value("application/x-clip-entry") == "1");
    REQUIRE(eventually([&] { return notifications.told.size() == 1; }));

    const OtherCopy other("other");
    REQUIRE(eventually([] { return QApplication::clipboard()->text() == u"other"; }));
    test.show();
    test.hit(Qt::Key_2, Qt::AltModifier | Qt::ShiftModifier);
    REQUIRE(eventually([&] { return test.said("quickFailure") == u"В этой записи нет простого текста"; }));
    keepPicture(test, "failure");
    CHECK(test.quick->isVisible());
    CHECK_FALSE(test.quick->isBusy());
    CHECK(keysDrawn(test) == 2);
    CHECK(QApplication::clipboard()->text() == u"other");
    CHECK(notifications.told.size() == 1);
    test.hit(Qt::Key_Up); // the message has been read
    CHECK(test.said("quickFailure").isEmpty());
    test.hit(Qt::Key_Return);
    CHECK(eventually([&] { return !test.quick->isVisible(); }));
}

TEST_CASE("Entry has gone")
{
    PlayedNotifications notifications;
    QuickTest test;
    prepare(test.file, [](HistoryStore& store) { addTexts(store, "text", 5); });
    test.begin();
    test.show();
    QApplication::clipboard()->setText("before");
    test.hit(Qt::Key_Down);
    bool isRemoved = false;
    test.service->remove({test.listed().at(1).id}, test.quick.get(), [&](const Result<qint64>& done) { isRemoved = done.ok(); });
    REQUIRE(eventually([&] { return isRemoved; }));
    test.hit(Qt::Key_Return);
    REQUIRE(eventually([&] { return test.said("quickFailure") == u"Не удалось скопировать: записи больше нет"; }));
    CHECK(test.quick->isVisible());
    CHECK(QApplication::clipboard()->text() == u"before");
    QTest::qWait(100);
    CHECK(notifications.told.isEmpty());
}

TEST_CASE("Window loses the keyboard after the choice")
{
    PlayedNotifications notifications;
    QuickTest test;
    prepare(test.file, [](HistoryStore& store) { addTexts(store, "text", 5); });
    test.begin();
    test.show();
    QApplication::clipboard()->setText("before");
    const bool isGone = GENERATE(false, true);
    if (isGone) {
        test.hit(Qt::Key_Control); // so that the list stands still
        bool isRemoved = false;
        test.service->remove({test.listed().at(0).id}, test.quick.get(), [&](const Result<qint64>& done) { isRemoved = done.ok(); });
        REQUIRE(eventually([&] { return isRemoved; }));
    }
    QWidget other;
    {
        Occupied busy(*test.service);
        test.hit(Qt::Key_Return);
        other.show();
        other.activateWindow();
        REQUIRE(QTest::qWaitForWindowActive(&other));
        CHECK(eventually([&] { return !test.quick->isVisible(); }));
        CHECK(notifications.told.isEmpty());
        busy.release();
    }
    REQUIRE(eventually([&] { return notifications.told.size() == 1; }));
    CHECK(notifications.told.first().title == (isGone ? u"Не удалось скопировать: записи больше нет" : u"Скопировано. Нажмите Ctrl+V"));
    CHECK(QApplication::clipboard()->text() == (isGone ? u"before" : u"text 5"));
    CHECK_FALSE(test.quick->isVisible());
}

TEST_CASE("Window loses the keyboard before the list is there")
{
    PlayedNotifications notifications;
    QuickTest test;
    prepare(test.file, [](HistoryStore& store) { addTexts(store, "text", 5); });
    test.begin();
    test.show();
    QApplication::clipboard()->setText("before");
    QWidget other;
    bool isTold = true;
    {
        Occupied busy(*test.service);
        test.typeWord("text 4");
        SECTION("by another window")
        {
            test.hit(Qt::Key_Return);
            other.show();
            other.activateWindow();
            REQUIRE(QTest::qWaitForWindowActive(&other));
        }
        SECTION("by the hotkey")
        {
            test.hit(Qt::Key_1, Qt::AltModifier);
            test.quick->toggle();
        }
        SECTION("by Esc, which takes the choice back")
        {
            test.hit(Qt::Key_Return);
            test.hit(Qt::Key_Escape);
            isTold = false;
        }
        CHECK(eventually([&] { return !test.quick->isVisible(); }));
        busy.release();
    }
    CHECK(eventually([&] { return !notifications.told.isEmpty(); }, 1'000) == isTold);
    if (isTold)
        CHECK(notifications.told.value(0).title == u"Не удалось скопировать: окно закрылось раньше, чем нашлась запись");
    CHECK(notifications.told.size() == (isTold ? 1 : 0));
    CHECK(QApplication::clipboard()->text() == u"before");
}

TEST_CASE("Desktop without notifications")
{
    QuickTest test;
    prepare(test.file, [](HistoryStore& store) { addTexts(store, "text", 5); });
    test.begin();
    test.show();
    PauseMeter pauses;
    test.hit(Qt::Key_Return);
    CHECK(eventually([&] { return !test.quick->isVisible(); }, 1'000));
    QTest::qWait(300);
    CHECK(pauses.longestMs() < 200);
    CHECK(QApplication::clipboard()->text() == u"text 5");
}

TEST_CASE("Closed without a choice")
{
    PlayedNotifications notifications;
    QuickTest test;
    prepare(test.file, [](HistoryStore& store) { addTexts(store, "text", 5); });
    test.begin();
    test.show();
    QApplication::clipboard()->setText("before");
    QWidget other;
    SECTION("by Esc, with a search")
    {
        test.typeWord("text");
        test.hit(Qt::Key_Escape);
        CHECK_FALSE(test.quick->isVisible());
    }
    SECTION("by another window")
    {
        other.show();
        other.activateWindow();
        REQUIRE(QTest::qWaitForWindowActive(&other));
    }
    SECTION("by opening it once more")
    {
        test.quick->toggle();
        CHECK_FALSE(test.quick->isVisible());
    }
    CHECK(eventually([&] { return !test.quick->isVisible(); }));
    QTest::qWait(200);
    CHECK(QApplication::clipboard()->text() == u"before");
    CHECK(notifications.told.isEmpty());
    test.quick->toggle();
    REQUIRE(test.isSettled());
    CHECK(test.quickTitles() == named("text", 5, 1));
}

TEST_CASE("Window waits for the released keys")
{
    PlayedNotifications notifications;
    QuickTest test;
    prepare(test.file, [](HistoryStore& store) { addTexts(store, "text", 5); });
    test.begin();
    test.show();
    QApplication::clipboard()->setText("before");
    QWidget* field = test.part("quickSearch");
    const auto send = [&](QEvent::Type type, int key, quint32 code, bool isRepeat = false) {
        QKeyEvent event(type, key, Qt::NoModifier, code, 0, 0, {}, isRepeat);
        QApplication::sendEvent(field, &event);
    };
    send(QEvent::KeyRelease, Qt::Key_V, 55); // of the hotkey, pressed before the window was there
    send(QEvent::KeyPress, Qt::Key_Shift, 50);
    send(QEvent::KeyPress, Qt::Key_Return, 36);
    REQUIRE(eventually([] { return QApplication::clipboard()->text() == u"text 5"; }));
    for (int i = 0; i < 5; ++i) {
        send(QEvent::KeyRelease, Qt::Key_Return, 36, true);
        send(QEvent::KeyPress, Qt::Key_Return, 36, true);
    }
    QTest::qWait(100);
    CHECK(test.quick->isVisible());
    CHECK(test.quick->isBusy());
    CHECK(test.chosen.size() == 1);
    CHECK(notifications.told.isEmpty());
    SECTION("released")
    {
        send(QEvent::KeyRelease, Qt::Key_Return, 36);
        CHECK(test.quick->isVisible());
        send(QEvent::KeyRelease, Qt::Key_Shift, 50);
    }
    SECTION("closed by Esc")
    {
        send(QEvent::KeyPress, Qt::Key_Escape, 9);
    }
    CHECK_FALSE(test.quick->isVisible());
    CHECK(eventually([&] { return notifications.told.size() == 1; }));
}

TEST_CASE("Small window is gone while it waits")
{
    QuickTest test;
    prepare(test.file, [](HistoryStore& store) { addTexts(store, "text", 5); });
    test.begin();
    test.show();
    {
        Occupied busy(*test.service);
        test.hit(Qt::Key_Return);
        SECTION("Clip quits") { test.quick.reset(); }
        SECTION("closed and opened again, and another choice")
        {
            test.quick->close();
            test.quick->open();
            test.hit(Qt::Key_2, Qt::AltModifier); // waits for the list
        }
        busy.release();
    }
    QTest::qWait(200);
    if (test.quick) {
        CHECK(eventually([&] { return !test.quick->isVisible(); }));
        CHECK(test.takeChosen() == QStringList{"text 5", "text 4"});
        CHECK(QApplication::clipboard()->text() == u"text 4");
    }
}

TEST_CASE("One picture in both windows")
{
    QuickTest test;
    prepare(test.file, [](HistoryStore& store) {
        for (int i = 0; i < 5; ++i)
            REQUIRE(store.add(pictureCopy(pngOf({1'500 + i, 1'000}), {1'500 + i, 1'000})));
    });
    test.begin();
    test.window->showFresh();
    REQUIRE(QTest::qWaitForWindowActive(test.window.get())); // else it could take the keyboard from the small one later
    test.show();
    REQUIRE(test.settled());
    CHECK(eventually([&] { return test.quick->contents().pictureCount() == 5 && test.window->contents().pictureCount() == 5; }));
    // Only the large one is left when the small window has gone.
    test.quick->close();
    CHECK(test.quick->contents().pictureCount() == 0);
    CHECK(test.window->contents().pictureCount() == 5);
}

TEST_CASE("Look of the small window")
{
    const bool dark = GENERATE(false, true);
    QuickTest test;
    test.scheme.set(dark ? Qt::ColorScheme::Light : Qt::ColorScheme::Dark); // the right one comes later
    const QDateTime now = QDateTime::currentDateTime();
    const Files files;
    prepare(test.file, [&](HistoryStore& store) {
        const auto add = [&](NewEntry copy, int minutes, const QString& id, const QString& program, bool pinned = false) {
            copy.copiedAtMs = now.addSecs(-60LL * minutes).toMSecsSinceEpoch();
            copy.program = Program{id, program};
            const Result<qint64> entry = store.add(copy);
            REQUIRE(entry);
            if (pinned)
                REQUIRE(store.setPinned(entry.value(), true));
        };
        for (int i = 0; i < 24; ++i)
            add(textCopy(QString("Заметка %1").arg(24 - i)), 9'000 - i, "editor", "Редактор текста");
        add(pictureCopy(pngOf({2'400, 600}, "#cfe3d6"), {2'400, 600}), 5'000, "diagram", "Редактор схем", true);
        add(textCopy("С уважением, Анна Примерова"), 4'999, "mail", "Почта", true);
        add(textCopy("Реквизиты: ООО «Пример»"), 4'998, "editor", "Редактор текста", true);
        add(pictureCopy(pngOf({1'080, 2'340}, "#7a4f6d"), {1'080, 2'340}), 1'500, "chat", "Мессенджер");
        add(fileCopy({files.made("Отчёт за ноябрь.pdf")}), 190, "files", "Файлы");
        add(formattedCopy("Срок поставки — 10 рабочих дней", "<b>Срок поставки</b> — 10 рабочих дней"), 125, "writer", "LibreOffice Writer");
        add(fileCopy({files.made("Смета.docx"), files.made("План.pdf"), files.made("Акт.pdf")}), 65, "files", "Файлы");
        add(textCopy("https://example.com/tracking/000123"), 40, "web", "Браузер");
        add(fileCopy({files.made("Договор поставки № 45.docx")}), 25, "files", "Файлы");
        add(textCopy("Коллеги, напоминаю: отчёты за декабрь нужно согласовать с руководителем до 30 декабря. Форма отчёта прежняя."), 15, "chat", "Мессенджер");
        add(pictureCopy(pngOf({1'600, 1'200}, "#5b8fb9"), {1'600, 1'200}), 6, "web", "Браузер");
        add(textCopy("г. Примерск, ул. Образцовая, д. 10, офис 5"), 2, "mail", "Почта");
    });
    test.begin();
    test.show();
    test.scheme.set(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
    CHECK(test.quickTitles().size() == 32);
    CHECK(test.quick->windowTitle() == u"Clip, быстрая вставка");
    REQUIRE(eventually([&] { return test.listed().picture(1) && test.listed().picture(7); }));
    keepPicture(test, dark ? "dark" : "light");
    const Colours& colours = coloursOf(dark);
    int labels = 0;
    for (const Label* label : test.quick->findChildren<Label*>()) {
        if (!label->isVisible() || label->text().isEmpty())
            continue;
        ++labels;
        INFO(label->objectName().toStdString() << " '" << label->text().toStdString() << "'");
        CHECK(label->palette().color(QPalette::WindowText) == colours.mute);
    }
    CHECK(labels == 4);
    CHECK(test.part("quickSearch")->palette().color(QPalette::Text) == colours.ink);
    test.typeWord("Заметка");
    REQUIRE(test.isSettled());
    keepPicture(test, dark ? "search-dark" : "search-light");
    // The widths of the mockup.
    if (const Look look(dark, QApplication::font()); look.px(15) == 15) {
        const QMargins shadow = test.quick->contentsMargins();
        CHECK(test.quick->width() - shadow.left() - shadow.right() == 580);
        CHECK(test.quick->height() - shadow.top() - shadow.bottom() == 636);
    }
}

TEST_CASE("Another window becomes active just before the paste")
{
    PlayedNotifications notifications;
    PlayedPaste played;
    played.desktop.below = PlayedPasteDesktop::target();
    played.desktop.areKeysUp = false;
    played.desktop.result = Sent::Result::NotSent; // the desktop finds the target without the keyboard
    QuickTest test;
    prepare(test.file, [](HistoryStore& store) { addTexts(store, "text", 5); });
    test.begin();
    test.quick->pasteWith(played.desktop, played.paste);
    test.show();
    test.hit(Qt::Key_Return);
    REQUIRE(eventually([] { return QApplication::clipboard()->text() == u"text 5"; }));
    const bool isOther = GENERATE(true, false);
    INFO((isOther ? "another one" : "the program below itself"));
    if (isOther)
        played.desktop.below = PlayedPasteDesktop::target("another"); // the window has not heard of it yet
    played.desktop.areKeysUp = true;
    CHECK(eventually([&] { return notifications.told.size() == 1; }));
    CHECK_FALSE(test.quick->isVisible());
    CHECK(played.desktop.activated == (isOther ? 0 : 1)); // the user's window keeps the keyboard
}

TEST_CASE("Release of a key never comes in the small window")
{
    PlayedNotifications notifications;
    PlayedPaste played;
    const bool pastes = GENERATE(true, false);
    INFO((pastes ? "paste" : "copy"));
    if (pastes)
        played.desktop.below = PlayedPasteDesktop::target();
    QuickTest test;
    prepare(test.file, [](HistoryStore& store) { addTexts(store, "text", 5); });
    test.begin();
    test.quick->pasteWith(played.desktop, played.paste);
    test.show();
    QTest::keyPress(QApplication::focusWidget(), Qt::Key_Return);
    REQUIRE(eventually([] { return QApplication::clipboard()->text() == u"text 5"; }));
    CHECK(test.quick->isVisible());
    CHECK(eventually([&] { return !test.quick->isVisible(); }, 6'000));
    CHECK(eventually([&] { return notifications.told.size() == 1; }));
    CHECK(played.desktop.sent.isEmpty());
}

TEST_CASE("Nothing is called copied before it is")
{
    PlayedNotifications notifications;
    PlayedPaste played;
    played.desktop.below = PlayedPasteDesktop::target();
    played.desktop.areKeysUp = false;
    QuickTest test;
    prepare(test.file, [](HistoryStore& store) { addTexts(store, "text", 5); });
    test.begin();
    test.quick->pasteWith(played.desktop, played.paste);
    test.show();
    QWidget other;
    {
        Occupied busy(*test.service);
        test.hit(Qt::Key_Return);
        other.show();
        other.activateWindow();
        REQUIRE(QTest::qWaitForWindowActive(&other));
        CHECK(eventually([&] { return !test.quick->isVisible(); }));
        QTest::qWait(500); // the paste has given up
        CHECK(notifications.told.isEmpty());
        busy.release();
    }
    CHECK(eventually([&] { return notifications.told.size() == 1; }));
    CHECK(notifications.told.value(0).title == u"Скопировано. Нажмите Ctrl+V");
    CHECK(QApplication::clipboard()->text() == u"text 5");
}

TEST_CASE("Program below is asked for when the window opens")
{
    PlayedNotifications notifications;
    PlayedPaste played;
    played.desktop.below = PlayedPasteDesktop::target("old");
    QuickTest test;
    prepare(test.file, [](HistoryStore& store) { addTexts(store, "text", 5); });
    test.begin();
    test.quick->pasteWith(played.desktop, played.paste);
    played.desktop.beforeActive = [&] { played.desktop.below = PlayedPasteDesktop::target("new"); };
    test.quick->open();
    test.show();
    CHECK(test.said("quickEnter") == u"вставить");
    test.hit(Qt::Key_Return);
    CHECK(eventually([&] { return played.desktop.sent == QStringList{"new"}; }));
    SECTION("closed before the answer")
    {
        played.desktop.beforeActive = [] {};
        test.quick->open();
        test.quick->dismiss(); // as when Clip quits
        QTest::qWait(100);
        CHECK_FALSE(test.quick->isVisible());
    }
    SECTION("called again before the answer")
    {
        for (const int times : {2, 3}) {
            INFO(times);
            for (int i = 0; i < times; ++i) {
                played.desktop.beforeActive = [] {};
                test.quick->toggle();
            }
            QTest::qWait(100);
            CHECK(test.quick->isVisible() == (times % 2 == 1)); // an even number ends as it began
        }
    }
}

TEST_CASE("Paste of the small window is taken over")
{
    PlayedNotifications notifications;
    PlayedPaste played;
    played.desktop.below = PlayedPasteDesktop::target();
    played.desktop.areKeysUp = false;
    QuickTest test;
    prepare(test.file, [](HistoryStore& store) { addTexts(store, "text", 5); });
    test.begin();
    test.quick->pasteWith(played.desktop, played.paste);
    test.show();
    {
        std::optional<Occupied> busy;
        const bool isRead = GENERATE(true, false);
        INFO((isRead ? "after the entry has been copied" : "before"));
        if (!isRead)
            busy.emplace(*test.service);
        test.hit(Qt::Key_Return);
        if (isRead)
            REQUIRE(eventually([] { return QApplication::clipboard()->text() == u"text 5"; }));
        QTest::qWait(50);
        played.paste.takeOver(); // by the function for pasting without formatting
        if (busy)
            busy->release();
    }
    CHECK(eventually([&] { return !test.quick->isVisible(); }));
    CHECK(eventually([&] { return notifications.told.size() == 1; }));
    CHECK(notifications.told.value(0).title == u"Скопировано. Нажмите Ctrl+V");
    CHECK(QApplication::clipboard()->text() == u"text 5");
    CHECK(played.desktop.sent.isEmpty());
}

namespace {

// Both windows over a program that can be pasted into. They say with `choose` what the user does.
struct ChoosingWindows {
    PlayedNotifications notifications;
    PlayedPaste played;
    QuickTest test;

    explicit ChoosingWindows(const Choosing& choosing, const std::function<void(HistoryStore&)>& fill = {}, Language language = Language::Russian)
    {
        prepare(test.file, fill ? fill : [](HistoryStore& store) {
            for (int i = 1; i <= 8; ++i)
                REQUIRE(store.add(formattedCopy(QString("entry %1").arg(i), QString("<b>entry %1</b>").arg(i).toUtf8(), i * 1'000)));
        });
        test.language = language;
        played.desktop.below = played.desktop.before = PlayedPasteDesktop::target();
        test.begin();
        test.quick->pasteWith(played.desktop, played.paste);
        test.window->attach(played.desktop, played.paste);
        set(choosing);
    }
    void set(const Choosing& choosing)
    {
        test.quick->setChoosing(choosing);
        test.window->setChoosing(choosing);
    }
    QStringList told() const
    {
        QStringList result;
        for (const PlayedNotifications::Told& one : notifications.told)
            result << one.title;
        return result;
    }
    void forget()
    {
        played.desktop.below = PlayedPasteDesktop::target();
        played.desktop.sent.clear();
        notifications.told.clear();
        QApplication::clipboard()->setText("untouched");
    }
    void openMain()
    {
        played.desktop.below.reset(); // no other window is active then
        test.window->showFresh();
        REQUIRE(QTest::qWaitForWindowActive(test.window.get()));
        REQUIRE(test.settled());
        REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    }
    // In the small window, which it opens; `way` is "Enter", "Alt+2" or "click" and stands for the second row unless it is Enter.
    void chooseSmall(const QString& way, Qt::KeyboardModifiers shift = Qt::NoModifier)
    {
        test.show();
        if (way == u"Enter")
            test.hit(Qt::Key_Return, shift);
        else if (way == u"Alt+2")
            test.hit(Qt::Key_2, Qt::AltModifier | shift);
        else
            QTest::mouseClick(test.rows()->viewport(), Qt::LeftButton, shift, test.middleOf(1));
        REQUIRE(eventually([&] { return !test.quick->isVisible(); }));
    }
    [[nodiscard]] bool isPasted(int times = 1) { return eventually([&] { return played.desktop.sent.size() == times; }); }
    [[nodiscard]] bool mainSaysCopied()
    {
        return eventually([&] { return test.child("copied")->isVisible() && test.label("copied") == u"Скопировано"; });
    }
};

const QString pressCtrlV = QStringLiteral("Скопировано. Нажмите Ctrl+V");

// The clipboard as other programs read it: the text and, with formatting, the same bytes.
void checkClipboard(const QString& text, bool isPlain)
{
    const auto found = pasted();
    CHECK(QString::fromUtf8(found.value("text/plain")) == text);
    CHECK(found.value("text/html") == (isPlain ? QByteArray() : "<b>" + text.toUtf8() + "</b>"));
}

} // namespace

TEST_CASE("Only copying from both windows")
{
    ChoosingWindows both({.pastes = false});
    for (const auto& [way, text] : {std::pair("Enter", "entry 8"), std::pair("click", "entry 7"), std::pair("Alt+2", "entry 7")}) {
        INFO(way);
        both.forget();
        both.chooseSmall(way);
        CHECK(eventually([&] { return both.told() == QStringList{pressCtrlV}; }));
        checkClipboard(text, false);
        CHECK(both.played.desktop.activated == 0);
    }
    both.forget();
    both.openMain();
    both.test.press(Qt::Key_Return);
    CHECK(both.mainSaysCopied());
    checkClipboard("entry 8", false);
    QTest::qWait(400); // longer than a paste takes
    CHECK(both.test.window->isVisible());
    CHECK(both.played.desktop.sent.isEmpty());
    CHECK(both.told().isEmpty());

    // Pasting again, without opening anything anew.
    both.set({});
    both.test.press(Qt::Key_Return);
    CHECK(both.isPasted());
    CHECK_FALSE(both.test.window->isVisible());
}

TEST_CASE("Only copying names the keys of a terminal")
{
    ChoosingWindows both({.pastes = false});
    const auto tells = [&](const std::optional<Target>& below, const QString& words) {
        INFO(words.toStdString());
        both.forget();
        both.played.desktop.below = below;
        both.chooseSmall("Enter");
        CHECK(eventually([&] { return both.told() == QStringList{words}; }));
        CHECK(both.played.desktop.sent.isEmpty());
    };
    Target terminal = PlayedPasteDesktop::target("Konsole");
    terminal.keys = PasteKeys::CtrlShiftV;
    tells(terminal, "Скопировано. Нажмите Ctrl+Shift+V");
    terminal.keys = PasteKeys::CtrlShiftInsert;
    tells(terminal, "Скопировано. Нажмите Ctrl+Shift+Insert");
    terminal.canPaste = false;
    tells(terminal, "Скопировано. Вставьте командой самой программы");
    tells(std::nullopt, pressCtrlV);
}

TEST_CASE("Shift changes its meaning")
{
    const bool isPlain = GENERATE(true, false);
    INFO((isPlain ? "without formatting by default" : "with formatting by default"));
    ChoosingWindows both({.isPlain = isPlain});
    for (const Qt::KeyboardModifier shift : {Qt::NoModifier, Qt::ShiftModifier}) {
        const bool leavesOut = isPlain != (shift == Qt::ShiftModifier);
        INFO((shift ? "with Shift" : "without Shift"));
        for (const auto& [way, text] : {std::pair("Enter", "entry 8"), std::pair("click", "entry 7"), std::pair("Alt+2", "entry 7")}) {
            INFO(way);
            both.forget();
            both.chooseSmall(way, shift);
            CHECK(both.isPasted());
            checkClipboard(text, leavesOut);
            CHECK(both.test.takeChosen() == QStringList{QString(text) + (leavesOut ? " plain" : "")});
        }
        both.forget();
        both.openMain();
        both.test.press(Qt::Key_Return, shift);
        CHECK(both.isPasted());
        checkClipboard("entry 8", leavesOut);
        CHECK_FALSE(both.test.window->isVisible());
    }
}

TEST_CASE("Entries that have no plain form")
{
    const QByteArray png = pngOf({30, 20}), rtf = "{\\rtf1 x}";
    const Files files;
    ChoosingWindows both({.isPlain = true}, [&](HistoryStore& store) {
        NewEntry onlyRtf;
        onlyRtf.formats = {{"text/rtf", rtf}};
        REQUIRE(store.add(onlyRtf));
        REQUIRE(store.add(fileCopy({files.made("a.txt"), files.made("b.txt")}, 2'000)));
        REQUIRE(store.add(pictureCopy(png, {30, 20}, "image/png", 3'000)));
    });
    const auto check = [&](int row) {
        CHECK(both.isPasted());
        const auto found = pasted();
        if (row == 0)
            CHECK(found.value("image/png") == png);
        else if (row == 1)
            CHECK(found.value("text/uri-list").count("file://") == 2);
        else
            CHECK(found.value("text/rtf") == rtf);
    };
    for (int row = 0; row < 3; ++row) {
        INFO(row);
        both.forget();
        both.test.show();
        for (int i = 0; i < row; ++i)
            both.test.hit(Qt::Key_Down);
        both.test.hit(Qt::Key_Return);
        check(row);
        CHECK_FALSE(both.test.quick->isVisible());
        both.forget();
        both.openMain();
        for (int i = 0; i < row; ++i)
            both.test.press(Qt::Key_Down);
        both.test.press(Qt::Key_Return);
        check(row);
        CHECK_FALSE(both.test.window->isVisible());
        CHECK_FALSE(both.told().contains("В этой записи нет простого текста"));
    }
}

TEST_CASE("Copying always takes everything")
{
    ChoosingWindows both({.pastes = GENERATE(true, false), .isPlain = true});
    WindowTest& test = both.test;
    both.openMain();
    test.press(Qt::Key_C, Qt::ControlModifier);
    REQUIRE(eventually([] { return QApplication::clipboard()->text() == u"entry 8"; }));
    checkClipboard("entry 8", false);
    both.forget();
    test.click("copy");
    REQUIRE(eventually([] { return QApplication::clipboard()->text() == u"entry 8"; }));
    checkClipboard("entry 8", false);
    both.forget();
    test.click("copyPlain");
    REQUIRE(eventually([] { return QApplication::clipboard()->text() == u"entry 8"; }));
    checkClipboard("entry 8", true);
    // The same button when Enter keeps formatting.
    both.set({});
    both.forget();
    test.click("copyPlain");
    REQUIRE(eventually([] { return QApplication::clipboard()->text() == u"entry 8"; }));
    checkClipboard("entry 8", true);
    CHECK(test.window->isVisible());
    CHECK(both.played.desktop.sent.isEmpty());
}

TEST_CASE("Copied without pasting")
{
    ChoosingWindows both({.isPlain = GENERATE(false, true)});
    const auto copies = [&](const QString& words) {
        both.test.show();
        both.test.hit(Qt::Key_Down);
        both.test.hit(Qt::Key_C, Qt::ControlModifier);
        CHECK(eventually([&] { return !both.test.quick->isVisible(); }));
        CHECK(eventually([&] { return both.told() == QStringList{words}; }));
        checkClipboard("entry 7", false);
        QTest::qWait(400); // longer than a paste takes
        CHECK(both.played.desktop.sent.isEmpty());
        CHECK(both.played.desktop.activated == 0);
        CHECK(both.told().size() == 1);
    };
    both.forget();
    copies(pressCtrlV);
    both.forget();
    both.played.desktop.below->keys = PasteKeys::CtrlShiftV;
    copies("Скопировано. Нажмите Ctrl+Shift+V");
    // The next Enter pastes as before.
    both.forget();
    both.chooseSmall("Enter");
    CHECK(both.isPasted());
}

TEST_CASE("Selected search text is copied")
{
    ChoosingWindows both({});
    both.forget();
    both.test.show();
    both.test.typeWord("entry");
    REQUIRE(both.test.isSettled());
    both.test.part<QLineEdit>("quickSearch")->selectAll();
    both.test.hit(Qt::Key_C, Qt::ControlModifier);
    CHECK(eventually([] { return QApplication::clipboard()->text() == u"entry"; }));
    QTest::qWait(100);
    CHECK(both.test.quick->isVisible());
    CHECK_FALSE(both.test.quick->isBusy());
    CHECK(both.test.field() == u"entry");
    CHECK(both.test.chosen.isEmpty());
    CHECK(both.told().isEmpty());
}

TEST_CASE("Copying without an entry")
{
    ChoosingWindows both({});
    QuickTest& test = both.test;
    both.forget();
    test.show();
    SECTION("nothing found")
    {
        test.typeWord("нет такого");
        REQUIRE(test.isSettled());
        test.hit(Qt::Key_C, Qt::ControlModifier);
        QTest::qWait(100);
        CHECK(test.said("quickMessage") == u"Ничего не найдено");
    }
    SECTION("it has left the history")
    {
        bool isRemoved = false;
        test.service->remove({test.listed().at(0).id}, test.quick.get(), [&](const Result<qint64>& done) { isRemoved = done.ok(); });
        REQUIRE(eventually([&] { return isRemoved; }));
        test.hit(Qt::Key_C, Qt::ControlModifier);
        CHECK(eventually([&] { return test.said("quickFailure") == u"Не удалось скопировать: записи больше нет"; }));
    }
    CHECK(test.quick->isVisible());
    CHECK(QApplication::clipboard()->text() == u"untouched");
    CHECK(both.told().isEmpty());
}

TEST_CASE("Copying before the result")
{
    QuickTest test;
    prepare(test.file, [](HistoryStore& store) {
        addTexts(store, "договор", 12);
        addTexts(store, "прочее", 20);
    });
    test.begin();
    test.show();
    Occupied busy(*test.service);
    test.typeWord("договор");
    const auto press = [&](bool isRepeat) {
        QKeyEvent event(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier, 54, 0, 0, {}, isRepeat);
        QApplication::sendEvent(test.part("quickSearch"), &event);
    };
    press(false);
    press(true);
    CHECK(test.chosen.isEmpty());
    busy.release();
    REQUIRE(eventually([&] { return !test.chosen.isEmpty(); }));
    for (int i = 0; i < 5; ++i)
        press(true);
    QTest::qWait(100);
    CHECK(test.takeChosen() == QStringList{"договор 12"});
}

TEST_CASE("Bottom line names the copy keys")
{
    const TextSize size = GENERATE(TextSize::Small, TextSize::Normal, TextSize::Large);
    const Language language = GENERATE(Language::Russian, Language::English);
    const bool isRussian = language == Language::Russian;
    ChoosingWindows both({}, {}, language);
    QuickTest& test = both.test;
    for (const bool isDark : {false, true}) {
        test.scheme.set(isDark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
        test.scheme.choose({.textSize = size});
        for (const bool isPlain : {false, true}) {
            both.set({.isPlain = isPlain});
            int widest = 0; // where Enter copies, the words are longer
            for (const bool pastes : {false, true}) {
                const QString name = QString("copy-keys-%1-%2-%3-%4%5").arg(isRussian ? "ru" : "en").arg(static_cast<int>(size))
                                         .arg(isDark ? "dark" : "light", isPlain ? "plain-" : "", pastes ? "pastes" : "copies");
                INFO(name.toStdString());
                both.played.desktop.below = pastes ? std::optional(PlayedPasteDesktop::target()) : std::nullopt;
                test.show();
                keepPicture(test, name);
                CHECK_FALSE(test.said("quickEnter").isEmpty());
                CHECK_FALSE(test.said("quickShiftEnter").isEmpty());
                CHECK(test.said("quickCopy") == (!pastes ? "" : isRussian ? "копировать" : "copy"));
                for (const QLabel* label : test.quick->findChildren<QLabel*>()) {
                    if (label->isVisible()) {
                        INFO(label->text().toStdString());
                        CHECK(label->width() >= label->sizeHint().width());
                    }
                }
                CHECK((isPlain || !test.said("quickTab").isEmpty()));
                if (pastes)
                    CHECK(test.quick->width() <= widest);
                widest = test.quick->width();
                test.quick->close();
            }
        }
    }
}

TEST_CASE("Words in all four cases")
{
    struct Case { Choosing choosing; QString enter, main, shift, copyKey, plainKey; };
    const bool isRussian = GENERATE(true, false);
    ChoosingWindows both({}, {}, isRussian ? Language::Russian : Language::English);
    QuickTest& test = both.test;
    both.openMain();
    const QList<Case> cases = isRussian
        ? QList<Case>{{{true, false}, "вставить", "вставить в «Редактор»", "без оформления", "Ctrl+C", ""},
                      {{true, true}, "вставить без оформления", "вставить в «Редактор» без оформления", "с оформлением", "Ctrl+C", ""},
                      {{false, false}, "копировать", "копировать", "без оформления", "Enter", "Shift+Enter"},
                      {{false, true}, "копировать без оформления", "копировать без оформления", "с оформлением", "Ctrl+C", "Enter"}}
        : QList<Case>{{{true, false}, "paste", "paste into “Редактор”", "without formatting", "Ctrl+C", ""},
                      {{true, true}, "paste without formatting", "paste into “Редактор” without formatting", "with formatting", "Ctrl+C", ""},
                      {{false, false}, "copy", "copy", "without formatting", "Enter", "Shift+Enter"},
                      {{false, true}, "copy without formatting", "copy without formatting", "with formatting", "Ctrl+C", "Enter"}};
    int number = 0;
    for (const Case& c : cases) {
        INFO(c.main.toStdString());
        both.set(c.choosing); // the main window is open
        both.played.desktop.below = PlayedPasteDesktop::target();
        CHECK(test.label("enterHint") == c.main);
        CHECK(test.child("enterHint")->isVisible());
        CHECK(test.child<Button>("copy")->key() == c.copyKey);
        CHECK(test.child<Button>("copyPlain")->key() == c.plainKey);
        test.show();
        CHECK(test.said("quickEnter") == c.enter);
        CHECK(test.said("quickShiftEnter") == c.shift); // and it is there: both fit
        const QString name = QString("choosing-%1-%2").arg(isRussian ? "ru" : "en").arg(++number);
        keepPicture(test, name);
        for (const Label* label : test.quick->findChildren<Label*>()) {
            if (label->isVisible()) {
                INFO(label->text().toStdString() << " at " << label->mapTo(test.quick.get(), QPoint()).x());
                CHECK(label->width() >= label->sizeHint().width());
            }
        }
        test.window->grab().save("main-" + name + ".png");
        test.quick->close();
    }
    // Without a program below it is as when only copying is wanted.
    both.set({.isPlain = true});
    both.played.desktop.below.reset();
    both.played.desktop.before.reset();
    both.played.desktop.tellChange();
    CHECK(test.label("enterHint") == cases[3].main);
    CHECK(test.child<Button>("copyPlain")->key() == u"Enter");
    test.show();
    CHECK(test.said("quickEnter") == cases[3].enter);
}

TEST_CASE("Small window keeps its rows")
{
    std::optional<QSize> size;
    std::optional<int> height;
    for (const Appearance& appearance : {Appearance(), Appearance{.density = Density::Compact}, Appearance{.hasRowDetails = false},
                                         Appearance{.density = Density::Compact, .hasRowDetails = false}}) {
        INFO("compact " << (appearance.density == Density::Compact) << ", details " << appearance.hasRowDetails);
        QuickTest test;
        prepare(test.file, [](HistoryStore& store) {
            for (int i = 0; i < 20; ++i) {
                const QByteArray number = QByteArray::number(i);
                const NewEntry copies[] = {textCopy("text " + number), pictureCopy(pngOf({100 + i, 20}), {100 + i, 20}),
                                           fileCopy({{"file:///nowhere/file" + number, false, 10, 1}}), textCopy("https://example.com/" + number)};
                REQUIRE(store.add(copies[i % 4]));
            }
        });
        test.scheme.choose(appearance);
        test.begin();
        test.show();
        CHECK(test.quick->size() == size.value_or(test.quick->size()));
        size = test.quick->size();
        const QList<int> rows = test.rows()->rowsInView();
        CHECK(rows.size() == 12);
        CHECK(keysDrawn(test) == 10);
        for (const int row : rows) {
            const QRect area = test.rows()->visualRect(test.listed().index(row));
            CHECK(area.height() == height.value_or(area.height()));
            height = area.height();
            CHECK(area.bottom() <= test.rows()->viewport()->height());
        }
        // What the row does not show is in the tool tip.
        CHECK(test.listed().index(0).data(Qt::ToolTipRole).toString().isEmpty() == appearance.hasRowDetails);
        CHECK(static_cast<const EntryDelegate*>(test.rows()->itemDelegate())->rowHeight() == *height);
    }
}

TEST_CASE("Small window in every text size")
{
    const TextSize size = GENERATE(TextSize::Small, TextSize::Normal, TextSize::Large);
    const Language language = GENERATE(Language::Russian, Language::English);
    // The other one is what a screen of 1920 x 1080 has left at 200 percent.
    const QSize screen = GENERATE(QSize(1'280, 800), QSize(960, 490));
    INFO("size " << static_cast<int>(size) << (language == Language::Russian ? ", Russian" : ", English") << ", screen " << screen.height());
    PlayedPaste played;
    played.desktop.below = PlayedPasteDesktop::target();
    QuickTest test;
    prepare(test.file, [](HistoryStore& store) { addTexts(store, "text", 40); });
    test.language = language;
    test.scheme.choose({.textSize = size});
    test.build();
    test.quick->setScreenSize(screen);
    test.quick->pasteWith(played.desktop, played.paste);
    test.window->openHistory();
    for (const Choosing& choosing : {Choosing{.pastes = false, .isPlain = false}, Choosing{.pastes = false, .isPlain = true}, // the longest words
                                     Choosing{.pastes = true, .isPlain = false}, Choosing{.pastes = true, .isPlain = true}}) {
        test.quick->setChoosing(choosing);
        test.show();
        const int height = test.rows()->visualRect(test.listed().index(0)).height();
        CHECK(test.rows()->viewport()->height() % height == 0); // only whole rows
        CHECK(test.rows()->rowsInView().size() >= (screen.height() == 800 ? 8 : 5));
        CHECK(test.quick->height() <= screen.height() * 9 / 10);
        CHECK(test.quick->width() <= screen.width());
        for (const char* name : {"quickEnter", "quickShiftEnter"}) {
            const auto* label = test.part<QLabel>(name);
            CHECK(label->isVisible());
            CHECK(label->width() >= label->sizeHint().width());
        }
        test.quick->close();
    }
}
