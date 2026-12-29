#include "help_window.hpp"
#include "printing.hpp"
#include "service_fixture.hpp"
#include "window_fixture.hpp"

#include <QClipboard>
#include <QListWidget>
#include <QAbstractTextDocumentLayout>
#include <QMimeData>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextLayout>
#include <QTextTable>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

HelpFacts onPlasma()
{
    return {.desktop = HelpDesktop::Plasma, .quick = "Ctrl+Alt+V", .history = "Ctrl+Alt+H", .enter = HelpFacts::Enter::Pastes, .hasHotkeys = true,
            .maxCopy = "64 МБ", .gnomeVersions = "48", .version = "1.2.3"};
}

// The open help, without the rest of Clip.
class HelpTest {
public:
    explicit HelpTest(const HelpFacts& facts = onPlasma(), Language language = Language::Russian) : wording(language)
    {
        window = std::make_unique<HelpWindow>(facts, scheme, wording);
        window->show();
        REQUIRE(QTest::qWaitForWindowActive(window.get()));
    }
    template <class T = QWidget>
    T* child(const char* name) const
    {
        T* found = window->findChild<T*>(QString::fromLatin1(name));
        if (!found)
            FAIL("no child " << name);
        return found;
    }
    QListWidget* list() const { return child<QListWidget>("parts"); }
    QTextBrowser* text() const { return child<QTextBrowser>("text"); }
    QString chosen() const { return list()->currentItem() ? list()->currentItem()->text() : QString(); }
    QString title() const { return text()->document()->firstBlock().text(); }
    int scrolled() const { return text()->verticalScrollBar()->value(); }
    QStringList parts() const
    {
        QStringList result;
        for (int row = 0; row < list()->count(); ++row) {
            if (list()->item(row)->flags() & Qt::ItemIsSelectable)
                result << list()->item(row)->text();
        }
        return result;
    }
    void click(const QString& part)
    {
        const QList<QListWidgetItem*> items = list()->findItems(part, Qt::MatchExactly);
        REQUIRE(items.size() == 1);
        list()->scrollToItem(items[0]);
        QTest::mouseClick(list()->viewport(), Qt::LeftButton, {}, list()->visualItemRect(items[0]).center());
    }
    // Selects these words, and they are in view.
    void find(const QString& words)
    {
        const QTextCursor found = text()->document()->find(words, 0, QTextDocument::FindCaseSensitively);
        INFO(words.toStdString());
        REQUIRE(!found.isNull());
        text()->setTextCursor(found);
        text()->ensureCursorVisible();
    }
    void clickLink(const QString& words)
    {
        find(words);
        QTextCursor inside = text()->textCursor();
        CHECK(inside.charFormat().isAnchor());
        inside.setPosition(inside.selectionStart() + 2);
        text()->setTextCursor(inside);
        QTest::mouseClick(text()->viewport(), Qt::LeftButton, {}, text()->cursorRect(inside).center());
    }
    static void press(Qt::Key key, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
    {
        REQUIRE(QApplication::focusWidget());
        QTest::keyClick(QApplication::focusWidget(), key, modifiers);
    }

    AppearanceSource scheme;
    Wording wording;
    std::unique_ptr<HelpWindow> window;
};

} // namespace

TEST_CASE("Reading the help")
{
    HelpTest help;
    CHECK(help.title() == u"Что умеет Clip");
    CHECK(help.chosen() == help.title());
    CHECK(help.parts().size() == 14); // without the one about GNOME
    CHECK(help.list()->count() == 14 + 3);
    CHECK(help.window->windowTitle() == u"Clip — справка");

    help.click("Вставить скопированное раньше");
    CHECK(help.title() == u"Вставить скопированное раньше");
    CHECK(help.chosen() == help.title());
    CHECK(help.scrolled() == 0);

    help.window->resize(help.window->minimumSize());
    help.clickLink("Вот возможные причины");
    CHECK(help.title() == u"Почему запись не вставилась");
    CHECK(help.chosen() == help.title());
    CHECK(help.scrolled() == 0);
    CHECK(help.text()->accessibleName() == help.title());

    // A key has room around it that nobody wants to have on the clipboard, and colours are of no use there.
    help.click("Вставить скопированное раньше");
    help.find("Нажмите");
    QTextCursor sentence = help.text()->textCursor();
    const int start = sentence.selectionStart();
    sentence.movePosition(QTextCursor::EndOfBlock);
    sentence.setPosition(start, QTextCursor::KeepAnchor);
    help.text()->setTextCursor(sentence);
    help.text()->setFocus();
    help.press(Qt::Key_C, Qt::ControlModifier);
    CHECK(QApplication::clipboard()->text() == QString("Нажмите Enter. Запись вставится туда, где стоял курсор."));
    CHECK_FALSE(QApplication::clipboard()->mimeData()->hasHtml());

    // Over a box the lines stay lines.
    help.click("Где хранится история");
    help.text()->selectAll();
    help.text()->setFocus();
    help.press(Qt::Key_C, Qt::ControlModifier);
    const QStringList lines = QApplication::clipboard()->text().split('\n', Qt::SkipEmptyParts);
    CHECK(lines.size() == 6);
    CHECK(std::ranges::all_of(QApplication::clipboard()->text(), [](QChar letter) { return letter == u'\n' || letter.isPrint(); }));
}

TEST_CASE("Help with the keyboard alone")
{
    HelpTest help;
    help.list()->setFocus();
    // Every part, past the headings of the groups.
    QStringList reached{help.title()};
    while (reached.size() < 30) {
        help.press(Qt::Key_Down);
        if (help.title() == reached.last())
            break;
        reached << help.title();
        CHECK(help.chosen() == help.title());
    }
    CHECK(reached == help.parts());
    help.press(Qt::Key_Home);
    CHECK(help.title() == help.parts().first());
    CHECK(help.list()->visualItemRect(help.list()->item(0)).top() >= 0); // with its heading

    help.press(Qt::Key_Down);
    REQUIRE(help.title() == u"Вставить скопированное раньше");
    const auto isMarked = [&](QWidget* widget) { // that it has the keyboard
        widget->setFocus();
        QTest::qWait(20);
        const QImage with = help.window->grab().toImage();
        widget->clearFocus();
        QTest::qWait(20);
        const QImage without = help.window->grab().toImage();
        widget->setFocus();
        return with != without;
    };
    CHECK(isMarked(help.list()));
    CHECK(isMarked(help.text()));
    CHECK(help.list()->accessibleName() == u"Разделы справки");
    CHECK(help.text()->accessibleName() == help.title());

    // Through the links, each of them selected.
    QStringList links;
    while (QApplication::focusWidget() == help.text() && links.size() < 10) {
        help.press(Qt::Key_Tab);
        if (QApplication::focusWidget() == help.text())
            links << help.text()->textCursor().selectedText();
    }
    CHECK(links == QStringList{"Вот возможные причины"});
    help.text()->setFocus();
    help.press(Qt::Key_Tab);
    help.press(Qt::Key_Return);
    CHECK(help.title() == u"Почему запись не вставилась");
    CHECK(help.text()->hasFocus());

    QList<int> levels;
    for (QTextBlock block = help.text()->document()->begin(); block.isValid(); block = block.next()) {
        if (block.blockFormat().headingLevel())
            levels << block.blockFormat().headingLevel();
    }
    CHECK(levels == QList{1, 2, 2, 2});
    QSignalSpy closed(help.window.get(), &HelpWindow::closed);
    help.press(Qt::Key_Escape);
    CHECK(closed.size() == 1);
    CHECK_FALSE(help.window->isVisible());
}

TEST_CASE("List of the help at the smallest size")
{
    const Language language = GENERATE(Language::Russian, Language::English);
    HelpTest help(onPlasma(), language);
    help.window->resize(help.window->minimumSize());
    REQUIRE(help.list()->verticalScrollBar()->maximum() > 0);
    for (int row = 0; row < help.list()->count(); ++row) {
        const QModelIndex index = help.list()->model()->index(row, 0);
        INFO(index.data().toString().toStdString());
        CHECK(help.list()->sizeHintForIndex(index).width() <= help.list()->viewport()->width());
    }
    // One and a half times as high as the letters, whatever the font thinks.
    help.click(help.parts()[1]);
    const QTextBlock paragraph = help.text()->document()->findBlockByNumber(5);
    const QTextLayout* lines = paragraph.layout();
    REQUIRE(lines->lineCount() > 1);
    CHECK(std::abs(lines->lineAt(1).y() - lines->lineAt(0).y() - 1.5 * help.text()->document()->defaultFont().pixelSize()) <= 1);
}

TEST_CASE("Limits stand in a box of their own")
{
    HelpTest help;
    for (const auto& [part, limit] : {std::pair("Пароли", "попадёт в историю"), std::pair("Где хранится история", "История не зашифрована")}) {
        help.click(part);
        for (const bool dark : {false, true}) {
            help.scheme.set(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
            const QTextCursor cursor = help.text()->document()->find(limit);
            REQUIRE(!cursor.isNull());
            REQUIRE(cursor.currentTable());
            const auto* layout = help.text()->document()->documentLayout();
            const QRectF limitArea = layout->blockBoundingRect(cursor.block()), title = layout->blockBoundingRect(help.text()->document()->firstBlock());
            const QImage drawn = help.text()->viewport()->grab().toImage();
            // The room around the text belongs to the box, and what is outside does not.
            CHECK(drawn.pixelColor(QPointF(limitArea.left() - 4, limitArea.center().y()).toPoint()).name() == coloursOf(dark).laterbg.name());
            CHECK(drawn.pixelColor(QPoint(drawn.width() - 4, qRound(title.center().y()))).name() == coloursOf(dark).win.name());
            const QImage side = help.list()->viewport()->grab().toImage();
            CHECK(side.pixelColor(side.width() - 2, 2).name() == coloursOf(dark).side.name());
            CHECK(cursor.charFormat().foreground().color() == coloursOf(dark).later);
        }
        help.scheme.set(Qt::ColorScheme::Light);
        QList<QTextFrame*> boxes = help.text()->document()->rootFrame()->childFrames();
        CHECK(boxes.size() == 1);
    }
}
