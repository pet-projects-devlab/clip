#include "file_fixture.hpp"
#include "file_view.hpp"
#include "window_fixture.hpp"

#include <QClipboard>
#include <QTextEdit>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

void fillWith(HistoryStore& store, int count)
{
    for (int i = count; i > 0; --i)
        REQUIRE(store.add(formattedCopy(QString("entry %1").arg(i), "<b>x</b>")));
}

QString clipboardText() { return QApplication::clipboard()->text(); }

} // namespace

TEST_CASE("Keys before the result")
{
    WindowTest test;
    prepare(test.file, [](HistoryStore& store) {
        REQUIRE(store.add(textCopy("договор 1")));
        REQUIRE(store.add(textCopy("договор 2")));
        REQUIRE(store.add(textCopy("другое")));
    });
    QApplication::clipboard()->clear();
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    const bool isRunning = GENERATE(false, true); // else it has not even started
    Occupied store(*test.service);
    test.type("договор");
    if (isRunning)
        QTest::qWait(test.timings.searchDelayMs + 50);
    CHECK(test.selected() == u"другое");
    test.press(Qt::Key_Delete);
    test.press(Qt::Key_P, Qt::ControlModifier);
    test.press(Qt::Key_Return);
    CHECK(test.titles().size() == 3);
    store.release();
    CHECK(eventually([] { return clipboardText() == u"договор 2"; }));
    CHECK(test.titles() == QStringList{"договор 2", "договор 1"});

    // Anything else that is typed takes the wish back.
    test.type(" 1");
    test.press(Qt::Key_Return);
    test.press(Qt::Key_Escape);
    REQUIRE(test.settled());
    QTest::qWait(100);
    CHECK(clipboardText() == u"договор 2");
    CHECK(test.titles() == QStringList{"другое", "договор 2", "договор 1"});
    CHECK_FALSE(test.child("undoOffer")->isVisible());
}

TEST_CASE("Whole work without a mouse")
{
    WindowTest test;
    prepare(test.file, [](HistoryStore& store) { fillWith(store, 60); });
    test.open();
    test.type("entry");
    REQUIRE(test.settled());
    test.press(Qt::Key_Down);
    CHECK(test.selected() == u"entry 2");
    test.press(Qt::Key_PageDown);
    const QString further = test.selected();
    CHECK(further.section(' ', 1).toInt() > 5);
    CHECK(test.search()->hasFocus());
    test.press(Qt::Key_P, Qt::ControlModifier);
    CHECK(test.list().at(0).title == further);
    CHECK(test.selected() == further);
    test.press(Qt::Key_C, Qt::ControlModifier);
    CHECK(eventually([&] { return clipboardText() == further; }));
    test.press(Qt::Key_Delete);
    CHECK_FALSE(test.titles().contains(further));
    REQUIRE(eventually([&] { return test.child("undoOffer")->isVisible() && !test.child("copied")->isVisible(); }));
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));

    // Tab reaches every control once and comes back.
    QList<QWidget*> expected;
    for (QWidget* widget : test.window->findChildren<QWidget*>()) {
        if (widget->isVisible() && widget->isEnabled() && (widget->focusPolicy() & Qt::TabFocus) && !widget->focusProxy())
            expected << widget;
    }
    CHECK(expected.size() >= 16);
    QList<QWidget*> reached;
    do {
        reached << QApplication::focusWidget();
        test.press(Qt::Key_Tab);
    } while (QApplication::focusWidget() != test.search() && reached.size() < 50);
    CHECK(QSet(reached.begin(), reached.end()) == QSet(expected.begin(), expected.end()));
    CHECK(reached.size() == expected.size());

    test.press(Qt::Key_Tab);
    test.press(Qt::Key_Tab);
    test.press(Qt::Key_F, Qt::ControlModifier);
    CHECK(test.search()->hasFocus());
    CHECK(test.search()->selectedText() == u"entry");
    // Selected text goes before the entry.
    test.press(Qt::Key_C, Qt::ControlModifier);
    CHECK(clipboardText() == u"entry");
}

TEST_CASE("Selected text of the preview is copied")
{
    WindowTest test;
    prepare(test.file, [](HistoryStore& store) { REQUIRE(store.add(textCopy("one two"))); });
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    auto* preview = test.child<QTextEdit>("previewText");
    preview->setFocus();
    test.press(Qt::Key_C, Qt::ControlModifier); // nothing is selected yet, so it is the entry
    CHECK(eventually([] { return clipboardText() == u"one two"; }));
    test.press(Qt::Key_Right, Qt::ControlModifier | Qt::ShiftModifier);
    test.press(Qt::Key_C, Qt::ControlModifier);
    CHECK(clipboardText().trimmed() == u"one");
    CHECK(test.child("copied")->isVisible());
}

TEST_CASE("Delete key inside the search text")
{
    WindowTest test;
    prepare(test.file, [](HistoryStore& store) { fillWith(store, 3); });
    test.open();
    test.searchFor("entryy");
    test.press(Qt::Key_Left);
    test.press(Qt::Key_Delete);
    CHECK(test.search()->text() == u"entry");
    REQUIRE(test.settled());
    CHECK(test.titles().size() == 3);
    test.press(Qt::Key_Left, Qt::ShiftModifier);
    test.press(Qt::Key_Delete);
    CHECK(test.search()->text() == u"entr");
    REQUIRE(test.settled());
    CHECK(test.titles().size() == 3);
    test.press(Qt::Key_Delete);
    CHECK(test.search()->text() == u"entr");
    CHECK(test.titles() == QStringList{"entry 2", "entry 3"});

    // A key that is held to empty the field stops there.
    test.press(Qt::Key_Home);
    const auto hold = [&] {
        QKeyEvent repeated(QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier, {}, true);
        QApplication::sendEvent(test.search(), &repeated);
    };
    for (int i = 0; i < 4; ++i)
        hold();
    CHECK(test.search()->text().isEmpty());
    REQUIRE(test.settled());
    hold();
    CHECK(test.titles() == QStringList{"entry 2", "entry 3"});
}

TEST_CASE("Arrows at the ends of a list")
{
    WindowTest test;
    prepare(test.file, [](HistoryStore& store) {
        REQUIRE(store.add(textCopy("last")));
        REQUIRE(store.add(fileCopy({{"file:///nowhere/a", false, 1, 1}, {"file:///nowhere/b", false, 1, 1}})));
        REQUIRE(store.add(textCopy("first")));
    });
    test.open();
    for (QWidget* focused : std::initializer_list<QWidget*>{test.view(), test.search()}) {
        focused->setFocus();
        for (const Qt::Key key : {Qt::Key_Up, Qt::Key_PageUp, Qt::Key_Up}) {
            test.press(key);
            CHECK(test.view()->currentIndex().row() == 0);
        }
        for (const Qt::Key key : {Qt::Key_Down, Qt::Key_Down, Qt::Key_Down, Qt::Key_PageDown, Qt::Key_Down})
            test.press(key);
        CHECK(test.view()->currentIndex().row() == 2);
        test.press(Qt::Key_PageUp);
    }
    // The list of files keeps the arrows to itself.
    test.press(Qt::Key_Down);
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate() && test.child("fileList")->isVisible(); }));
    auto* files = test.child<FileList>("fileList");
    files->setFocus();
    for (const Qt::Key key : {Qt::Key_Up, Qt::Key_PageUp, Qt::Key_Down, Qt::Key_Down, Qt::Key_Down, Qt::Key_PageDown}) {
        test.press(key);
        CHECK(test.view()->currentIndex().row() == 1);
    }
    CHECK(files->currentIndex().row() == 1);
}

TEST_CASE("Focus is visible")
{
    WindowTest test;
    const bool dark = GENERATE(false, true);
    test.scheme.set(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
    prepare(test.file, [](HistoryStore& store) { fillWith(store, 3); });
    test.open();
    test.press(Qt::Key_Delete); // for the button in the offer
    REQUIRE(eventually([&] { return test.child("undoOffer")->isVisible() && test.window->isPreviewUpToDate(); }));
    const QColor ring = coloursOf(dark).acc;
    const auto picture = [&] {
        QTest::qWait(30);
        return test.window->grab().toImage();
    };
    // Round corners are smoothed, so a pixel may be a trace lighter.
    const auto isRing = [&](const QColor& colour) {
        return std::abs(colour.red() - ring.red()) + std::abs(colour.green() - ring.green()) + std::abs(colour.blue() - ring.blue()) < 60;
    };
    // The middle of its right edge.
    const auto edgeOf = [&](const char* name) {
        QWidget* widget = test.child(name);
        QRect area = widget->rect();
        if (widget == test.view()) {
            widget = test.view()->viewport();
            area = test.view()->visualRect(test.view()->currentIndex());
            area.setTop(area.bottom() - 30);
        } else if (widget == test.search() || QByteArray(name) == "previewText") {
            widget = widget->parentWidget();
            area = widget->rect();
        }
        return widget->mapTo(test.window.get(), QPoint(area.right(), area.center().y()));
    };
    for (const char* name : {"search", "chipAll", "chipText", "time", "list", "pin", "previewText", "copy", "copyPlain", "undoOfferButton"}) {
        INFO(name);
        QWidget* widget = test.child(name);
        (widget == test.search() ? test.view() : static_cast<QWidget*>(test.search()))->setFocus(Qt::TabFocusReason);
        const QImage before = picture();
        widget->setFocus(Qt::TabFocusReason);
        REQUIRE(widget->hasFocus());
        const QImage after = picture();
        const QPoint edge = edgeOf(name);
        int width = 0, longest = 0;
        for (int x = edge.x() - 12; x <= edge.x() + 6; ++x) {
            const bool isNew = isRing(after.pixelColor(x, edge.y())) && !isRing(before.pixelColor(x, edge.y()));
            width = isNew ? width + 1 : 0;
            longest = std::max(longest, width);
        }
        CHECK(longest >= 2);
    }
}
