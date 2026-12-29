#include "cut_off.hpp"
#include "help_window.hpp"
#include "helpers.hpp"
#include "program.hpp"
#include "version.hpp"
#include "printing.hpp"
#include "played_paste.hpp"
#include "recording_window_fixture.hpp"
#include "service_fixture.hpp"
#include "window_fixture.hpp"

#include <QClipboard>
#include <QListWidget>
#include <QAbstractTextDocumentLayout>
#include <QMenu>
#include <QMimeData>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextLayout>
#include <QTextTable>
#include <QTemporaryDir>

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
        // As the main window does it, before the others hear of a change.
        const auto colour = [this] { QApplication::setPalette(paletteOf(scheme.look().colours())); };
        colour();
        QObject::connect(&scheme, &AppearanceSource::changed, &scheme, colour);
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
    QLineEdit* search() const { return child<QLineEdit>("helpSearch"); }
    QAbstractButton* turner() const { return child<QAbstractButton>("forAllDesktops"); }
    // What is marked, in the order of the text.
    QStringList marks() const
    {
        QStringList result;
        for (const QTextEdit::ExtraSelection& mark : text()->extraSelections())
            result << mark.cursor.selectedText();
        return result;
    }
    bool isFirstMarkInView() const
    {
        const auto marked = text()->extraSelections();
        return !marked.isEmpty() && text()->viewport()->rect().contains(text()->cursorRect(marked.first().cursor));
    }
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
    // The number in its part of the first text that is in view.
    int first() const { return text()->cursorForPosition({text()->viewport()->width() / 2, 2}).block().userState(); }
    static void press(Qt::Key key, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
    {
        REQUIRE(QApplication::focusWidget());
        QTest::keyClick(QApplication::focusWidget(), key, modifiers);
    }

    AppearanceSource scheme;
    Wording wording;
    std::unique_ptr<HelpWindow> window;
};

// The whole text of each part in the list, as one reads it.
QMap<QString, QString> textsOf(HelpWindow& window)
{
    QMap<QString, QString> result;
    const auto* list = window.findChild<QListWidget*>("parts");
    const auto* text = window.findChild<QTextBrowser*>("text");
    for (int row = 0; row < list->count(); ++row) {
        if (!(list->item(row)->flags() & Qt::ItemIsSelectable))
            continue;
        window.findChild<QListWidget*>("parts")->setCurrentRow(row);
        QString words = text->toPlainText();
        result[list->item(row)->text()] = words.remove(QChar(0x202f));
    }
    return result;
}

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
    CHECK(help.search()->hasFocus());
    // Once around, in the order in which they are seen.
    QList<QWidget*> around;
    do {
        around << QApplication::focusWidget();
        help.press(Qt::Key_Tab);
    } while (QApplication::focusWidget() != help.search() && around.size() < 30);
    around.erase(std::unique(around.begin(), around.end()), around.end()); // the links are in the text
    CHECK(around == QList<QWidget*>{help.search(), help.list(), help.turner(), help.text()});
    // The search field moves the list.
    help.press(Qt::Key_Down);
    CHECK(help.title() == help.parts()[1]);
    help.press(Qt::Key_Up);
    CHECK(help.title() == help.parts()[0]);
    CHECK(help.search()->hasFocus());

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
        // The ring, not only a caret: much more of its colour.
        const auto coloured = [&] {
            const QImage picture = help.window->grab().toImage();
            int count = 0;
            for (int y = 0; y < picture.height(); ++y) {
                for (int x = 0; x < picture.width(); ++x)
                    count += picture.pixelColor(x, y).rgb() == coloursOf(false).acc.rgb();
            }
            return count;
        };
        const int with = coloured();
        widget->clearFocus();
        QTest::qWait(20);
        const int without = coloured();
        widget->setFocus();
        return with - without > widget->width();
    };
    CHECK(isMarked(help.search()));
    CHECK(isMarked(help.turner()));
    CHECK(help.search()->accessibleName() == u"Поиск по справке");
    CHECK(help.turner()->accessibleName() == u"Для всех рабочих столов");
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
    help.press(Qt::Key_F, Qt::ControlModifier);
    CHECK(help.search()->hasFocus());
    typeInto(help.search(), "пароль");
    help.press(Qt::Key_Tab);
    help.press(Qt::Key_F, Qt::ControlModifier);
    CHECK(help.search()->selectedText() == u"пароль");
    help.text()->setFocus();
    help.press(Qt::Key_Escape);
    CHECK(help.search()->text() == u"");
    CHECK(help.window->isVisible());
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

TEST_CASE("Search finds a part")
{
    HelpTest help;
    help.window->resize(help.window->minimumSize());
    const QStringList all = help.parts();
    help.click("Картинки и файлы");
    help.search()->setFocus();
    typeInto(help.search(), "ПАРОЛ браузер");
    CHECK(help.parts() == QStringList{"Пароли"});
    CHECK(help.title() == u"Пароли");
    CHECK(help.chosen() == u"Пароли");
    CHECK(help.marks().first() == u"Парол");
    CHECK(help.marks().contains("браузер"));
    CHECK(help.isFirstMarkInView());

    // Far down in the first one of several.
    help.search()->clear();
    typeInto(help.search(), "ctrl+f");
    CHECK(help.title() == u"Сочетания клавиш");
    CHECK(help.marks() == QStringList{"Ctrl+F"});
    CHECK(help.isFirstMarkInView());
    CHECK(help.scrolled() > 0);
    const int place = help.scrolled();

    help.search()->clear();
    CHECK(help.parts() == all);
    CHECK(help.title() == u"Сочетания клавиш");
    CHECK(help.chosen() == help.title());
    CHECK(help.marks().isEmpty());
    CHECK(help.scrolled() == place); // one goes on reading

    // As in the history.
    typeInto(help.search(), "найдет");
    CHECK(help.marks().contains("найдёт"));
    help.search()->clear();
    const QString title = help.title();
    typeInto(help.search(), "  ");
    CHECK(help.parts() == all);
    CHECK(help.title() == title);
    CHECK(help.marks().isEmpty());

    // A link out of what was found ends the search: the list has to show where one is.
    help.search()->clear();
    typeInto(help.search(), "Ptyxis Терминалы");
    CHECK(help.parts().isEmpty()); // Ptyxis is only on GNOME
    help.search()->clear();
    typeInto(help.search(), "xterm");
    CHECK(help.parts() == QStringList{"Почему запись не вставилась"});
    help.clickLink("Подробнее");
    CHECK(help.title() == u"Картинки и файлы");
    CHECK(help.chosen() == help.title());
    CHECK(help.search()->text() == u"");
}

TEST_CASE("Search without a result")
{
    HelpTest help;
    const QString hint = "Это есть в текстах для других рабочих столов";
    typeInto(help.search(), "абракадабра");
    CHECK(help.list()->count() == 0);
    CHECK(help.text()->toPlainText().contains("Ничего не найдено"));
    CHECK_FALSE(help.text()->toPlainText().contains(hint));
    CHECK(help.text()->accessibleName() == u"Ничего не найдено");
    help.search()->clear();
    CHECK(help.title() == u"Что умеет Clip");
    typeInto(help.search(), "AppIndicator");
    CHECK(help.list()->count() == 0);
    CHECK(help.text()->toPlainText().contains("Ничего не найдено"));
    CHECK(help.text()->toPlainText().contains(hint));

    help.turner()->click(); // while the search is there
    CHECK(help.parts() == QStringList{"Clip в GNOME"});
    CHECK(help.marks() == QStringList{"AppIndicator"});
    help.turner()->click();
    CHECK(help.list()->count() == 0);
    CHECK(help.text()->toPlainText().contains(hint));
    help.search()->clear();
    CHECK(help.title() == u"Что умеет Clip"); // the other one is not shown here
}

TEST_CASE("Texts for all desktops")
{
    {
        HelpTest help;
        const QStringList before = help.parts();
        CHECK_FALSE(before.contains("Clip в GNOME"));
        help.click("Что умеет Clip");
        CHECK_FALSE(help.text()->toPlainText().contains("GNOME"));
        help.turner()->click();
        CHECK(help.title() == u"Что умеет Clip");
        CHECK(help.text()->toPlainText().contains("GNOME\nВ GNOME для работы Clip нужно его расширение"));
        CHECK(help.parts().size() == before.size() + 1);
        help.click("Почему записи нет в истории");
        for (const char* desktop : {"KDE Plasma\n", "GNOME\n", "Другие рабочие столы\n"})
            CHECK(help.text()->toPlainText().contains(desktop));
        help.click("Clip в GNOME");
        CHECK(help.text()->toPlainText().startsWith("GNOME\nClip в GNOME\n"));

        // The part that is being read goes.
        help.turner()->click();
        CHECK(help.parts() == before);
        CHECK(help.title() == before.first());
        CHECK(help.chosen() == help.title());
        help.turner()->click();
    }
    HelpTest again;
    CHECK_FALSE(again.turner()->isChecked());
    CHECK_FALSE(again.parts().contains("Clip в GNOME"));
}

TEST_CASE("Look of the help is changed")
{
    QApplication::setCursorFlashTime(0);
    HelpTest help;
    help.window->resize(help.window->minimumSize());
    help.search()->setFocus();
    typeInto(help.search(), "clip");
    help.click("Вставить скопированное раньше");
    QScrollBar* bar = help.text()->verticalScrollBar();
    // In the middle of a text, not between two.
    bar->setValue(bar->maximum() / 3);
    const QTextBlock read = help.text()->cursorForPosition({help.text()->viewport()->width() / 2, 40}).block();
    const QRectF area = help.text()->document()->documentLayout()->blockBoundingRect(read);
    bar->setValue(qRound(area.center().y()));
    const int first = help.first();
    REQUIRE(first == read.userState());
    REQUIRE(first > 0);
    const auto isInView = [&] {
        const auto* document = help.text()->document();
        QTextBlock block = document->begin();
        while (block.userState() != first)
            block = block.next();
        const double at = document->documentLayout()->blockBoundingRect(block).center().y() - bar->value();
        UNSCOPED_INFO("at " << at << ", scrolled " << bar->value() << " of " << bar->maximum());
        return at >= 0 && at < help.text()->viewport()->height();
    };
    const auto stays = [&](const QString& title) {
        CHECK(help.title() == title);
        CHECK(help.chosen() == title);
        CHECK(help.search()->text() == u"clip");
        CHECK(help.marks().contains("Clip"));
        CHECK(isInView());

        HelpWindow fresh(onPlasma(), help.scheme, help.wording);
        fresh.resize(help.window->size());
        fresh.findChild<QLineEdit*>("helpSearch")->setText("clip");
        fresh.showPart("paste");
        fresh.show();
        REQUIRE(QTest::qWaitForWindowExposed(&fresh));
        const auto* text = fresh.findChild<QTextBrowser*>("text");
        CHECK(text->verticalScrollBar()->maximum() == bar->maximum());
        text->verticalScrollBar()->setValue(bar->value());
        CHECK(text->viewport()->grab().toImage() == help.text()->viewport()->grab().toImage());
        CHECK(fresh.windowTitle() == help.window->windowTitle());
        CHECK(fresh.minimumSize() == help.window->minimumSize());
        for (const char* name : {"helpSearch", "parts", "forAllDesktopsLabel", "forAllDesktops"}) {
            INFO(name);
            const auto *one = fresh.findChild<QWidget*>(name), *other = help.child(name);
            CHECK(one->geometry() == other->geometry());
            CHECK(one->accessibleName() == other->accessibleName());
        }
        fresh.findChild<QLineEdit*>("helpSearch")->clearFocus();
        help.search()->clearFocus();
        CHECK(fresh.findChild<QWidget*>("side")->grab().toImage() == help.child("side")->grab().toImage());
    };
    help.wording.setLanguage(Language::English);
    stays("Paste something copied earlier");
    CHECK(help.first() == first);
    help.scheme.set(Qt::ColorScheme::Dark);
    stays("Paste something copied earlier");
    CHECK(help.first() == first);
    help.scheme.choose({.textSize = TextSize::Large});
    stays("Paste something copied earlier");
    CHECK(help.first() == first);
    // The lines get longer and shorter.
    const QSize least = help.window->minimumSize();
    help.window->resize(least.width() + 300, least.height());
    CHECK(help.first() == first);
    help.window->resize(least);
    CHECK(help.first() == first);
    // The part nearly fits into the window, so the text can no longer be at the top.
    help.scheme.choose({.theme = Theme::Light, .textSize = TextSize::Small});
    help.wording.setLanguage(Language::Russian);
    stays("Вставить скопированное раньше");
}

TEST_CASE("Help in both languages and themes")
{
    const auto restore = qScopeGuard([before = QApplication::font()] { QApplication::setFont(before); });
    QFont font = QApplication::font();
    font.setPixelSize(QFontInfo(font).pixelSize() * GENERATE(1, 2));
    QApplication::setFont(font);
    for (const Language language : {Language::Russian, Language::English}) {
        for (const bool dark : {false, true}) {
            HelpFacts facts = onPlasma();
            facts.plain = "Win+Ctrl+Alt+Shift+V";
            HelpTest help(facts, language);
            help.scheme.set(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
            help.turner()->click();
            help.window->resize(help.window->minimumSize());
            QTest::qWait(20);
            const Colours& colours = coloursOf(dark);
            const QStringList wrong = cutOff(*help.window);
            INFO(wrong.join('\n').toStdString());
            CHECK(wrong.isEmpty());
            const QImage field = help.search()->grab().toImage();
            CHECK(field.pixelColor(field.width() - 3, 3).name() == colours.field.name());
            const QStringList parts = help.parts();
            CHECK(parts.size() == 15);
            for (const QString& part : parts) {
                help.click(part);
                INFO(part.toStdString() << (dark ? ", dark" : ", light"));
                REQUIRE(help.chosen() == part);
                REQUIRE(help.text()->accessibleName() == part);
                CHECK(help.text()->horizontalScrollBar()->maximum() == 0);
                for (QTextBlock block = help.text()->document()->begin(); block.isValid(); block = block.next()) {
                    const QString text = block.text();
                    const QTextLayout* layout = block.layout();
                    for (int i = 0; i < layout->lineCount(); ++i) {
                        const QTextLine line = layout->lineAt(i);
                        INFO(text.mid(line.textStart(), line.textLength()).toStdString());
                        CHECK(line.naturalTextWidth() <= line.width() + 1);
                        const int end = line.textStart() + line.textLength(); // not in the middle of a word
                        CHECK((end >= text.size() || !text[end - 1].isLetterOrNumber() || !text[end].isLetterOrNumber()));
                    }
                    for (auto piece = block.begin(); !piece.atEnd(); ++piece) {
                        const QColor ink = piece.fragment().charFormat().foreground().color();
                        INFO(piece.fragment().text().toStdString() << " " << ink.name().toStdString());
                        CHECK((ink == colours.ink || ink == colours.mute || ink == colours.acc || ink == colours.later));
                    }
                }
            }
        }
    }
}

TEST_CASE("Combinations change in the open help")
{
    HelpFacts facts = onPlasma();
    HelpTest help(facts);
    SECTION("in every part")
    {
        QMap<QString, QString> texts = textsOf(*help.window);
        facts.quick = "Win+B";
        help.window->setFacts(facts);
        for (QString& text : texts)
            text.replace("Ctrl+Alt+V", "Win+B");
        CHECK(textsOf(*help.window) == texts);
        CHECK(texts["Вставить скопированное раньше"].contains("Win+B"));
        facts.quick.clear();
        help.window->setFacts(facts);
        for (const QString& text : textsOf(*help.window)) {
            CHECK_FALSE(text.contains("Win+B"));
            CHECK_FALSE(text.contains("Ctrl+Alt+V"));
        }
        CHECK(textsOf(*help.window)["Вставить скопированное раньше"].contains("Горячие клавиши")); // where to set it
    }
    SECTION("while one reads")
    {
        help.window->resize(help.window->minimumSize());
        help.click("Сочетания клавиш");
        QScrollBar* bar = help.text()->verticalScrollBar();
        bar->setValue(bar->maximum() / 2);
        const int first = help.first();
        REQUIRE(first > 3);
        const QTextDocument* before = help.text()->document();
        help.window->setFacts(facts);
        CHECK(help.text()->document() == before); // nothing has changed
        // Two changes at once, and the text above gets longer.
        facts.pause = "Win+P";
        help.window->setFacts(facts);
        facts.plain = "Win+Shift+V";
        help.window->setFacts(facts);
        CHECK(help.title() == u"Сочетания клавиш");
        CHECK(help.first() == first);
    }
    SECTION("while a search is typed")
    {
        help.search()->setFocus();
        typeInto(help.search(), "win+b");
        CHECK(help.parts().isEmpty());
        facts.quick = "Win+B";
        help.window->setFacts(facts);
        CHECK(help.search()->text() == u"win+b");
        CHECK_FALSE(help.parts().isEmpty());
        CHECK(help.parts().contains(help.title()));
        CHECK(help.chosen() == help.title());
        CHECK(help.marks().contains("Win+B"));
        CHECK(help.isFirstMarkInView());
        CHECK(QApplication::focusWidget() == help.search());
        facts.quick = "Win+Y";
        help.window->setFacts(facts);
        CHECK(help.parts().isEmpty());
        CHECK(help.title() == u"Ничего не найдено");
        CHECK(help.marks().isEmpty());
    }
}

TEST_CASE("Open help follows the program")
{
    const HistoryFile file;
    const QTemporaryDir folder;
    Recording::Settings recording;
    recording.recorder = "/nonexistent";
    ClipApp clip(file.path(), Language::Russian, recording, folder.filePath("clip.conf"));
    REQUIRE(clip.start() == ClipApp::Start::Running);
    Settings& settings = clip.retention().settings();
    HelpFacts expected{.desktop = HelpDesktop::X11, .quick = "Ctrl+Alt+V", .history = "Ctrl+Alt+H", .enter = HelpFacts::Enter::Pastes, .hasHotkeys = true,
                       .maxCopy = "64 МБ", .version = QString::fromLatin1(handover::version)};
    AppearanceSource scheme;
    const auto isShown = [&](Language language = Language::Russian) {
        const Wording wording(language);
        expected.gnomeVersions = gnomeVersions(wording);
        HelpWindow right(expected, scheme, wording);
        const QMap<QString, QString> texts = textsOf(right);
        return eventually([&] { return clip.helpWindow() && textsOf(*clip.helpWindow()) == texts; });
    };
    clip.openHelp();
    CHECK(isShown());

    settings.setMaxCopyBytes(5 * 1024 * 1024);
    expected.maxCopy = "5 МБ";
    CHECK(isShown());
    for (const Choosing& choosing : {Choosing{false, false}, Choosing{false, true}, Choosing{true, true}, Choosing{true, false}}) {
        General general = settings.general();
        general.choosing = choosing;
        settings.setGeneral(general);
        expected.enter = choosing.pastes ? HelpFacts::Enter::Pastes : HelpFacts::Enter::OnlyCopies;
        expected.leavesFormatting = choosing.isPlain;
        CHECK(isShown());
    }

    const auto enter = [&](Qt::Key key, Qt::KeyboardModifiers held) {
        clip.openSettings({}, SettingsPage::Hotkeys);
        REQUIRE(QTest::qWaitForWindowActive(clip.settingsWindow()));
        QTest::mouseClick(clip.settingsWindow()->findChild<QPushButton*>("quickKeys"), Qt::LeftButton);
        for (const auto type : {QEvent::KeyPress, QEvent::KeyRelease}) {
            QKeyEvent event(type, key, held);
            QApplication::sendEvent(QApplication::focusWidget(), &event);
        }
    };
    enter(Qt::Key_B, Qt::MetaModifier);
    expected.quick = "Win+B";
    CHECK(isShown());
    enter(Qt::Key_Backspace, {});
    expected.quick.clear();
    CHECK(isShown());

    Appearance appearance = settings.appearance();
    appearance.language = LanguageChoice::English;
    settings.setAppearance(appearance);
    expected.maxCopy = "5 MB";
    CHECK(isShown(Language::English));

    // While it is closed.
    clip.helpWindow()->close();
    CHECK(eventually([&] { return !clip.helpWindow(); }));
    settings.setMaxCopyBytes(16 * 1024 * 1024);
    expected.maxCopy = "16 MB";
    clip.openHelp();
    CHECK(isShown(Language::English));
}

namespace {

// The whole program, without a recorder.
class ClipWithHelp {
public:
    ClipWithHelp()
    {
        Recording::Settings recording;
        recording.recorder = "/nonexistent";
        clip = std::make_unique<ClipApp>(m_file.path(), Language::Russian, recording, m_folder.filePath("clip.conf"));
        REQUIRE(clip->start() == ClipApp::Start::Running);
        toMain();
    }
    void toMain() const
    {
        clip->window().showFresh();
        clip->window().activateWindow();
        REQUIRE(eventually([&] { return clip->window().isUpToDate() && clip->window().isActiveWindow(); }));
    }
    static int windows()
    {
        return static_cast<int>(std::ranges::count_if(QApplication::topLevelWidgets(), [](const QWidget* one) { return one->objectName() == u"help" && one->isVisible(); }));
    }
    // One window, in front, with this part.
    [[nodiscard]] bool shows(const QString& part) const
    {
        const bool isThere = eventually([&] { return windows() == 1 && clip->helpWindow() && clip->helpWindow()->isActiveWindow() && title() == part; });
        if (!isThere)
            UNSCOPED_INFO(windows() << " windows, the part " << title().toStdString());
        return isThere;
    }
    QString title() const { return clip->helpWindow() ? text()->document()->firstBlock().text() : QString(); }
    QTextBrowser* text() const { return clip->helpWindow()->findChild<QTextBrowser*>("text"); }
    void closeHelp() const
    {
        clip->helpWindow()->close();
        REQUIRE(eventually([&] { return !clip->helpWindow(); }));
    }
    // A line of the menu of the main window; what it says.
    QString choose(const char* name) const
    {
        clip->window().findChild<QPushButton*>("menu")->click();
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        REQUIRE(menu);
        auto* action = menu->findChild<QAction*>(name);
        REQUIRE(action);
        const QString words = action->text();
        action->trigger();
        menu->close();
        return words;
    }
    void pressInMain(Qt::Key key) const { QTest::keyClick(clip->window().findChild<QLineEdit*>("search"), key); }

    std::unique_ptr<ClipApp> clip;

private:
    const HistoryFile m_file;
    const QTemporaryDir m_folder;
};

} // namespace

TEST_CASE("Help opens in each way")
{
    const QString firstPart = "Что умеет Clip";
    SECTION("from the windows")
    {
        const ClipWithHelp test;
        CHECK(test.choose("help") == u"Справка");
        CHECK(test.shows(firstPart));
        test.closeHelp();
        test.toMain();
        test.pressInMain(Qt::Key_F1);
        CHECK(test.shows(firstPart));
        test.closeHelp();

        // Also when the main window is not open.
        test.clip->window().close();
        const std::pair<SettingsPage, QString> pages[] = {{SettingsPage::General, "Вставить скопированное раньше"}, {SettingsPage::History, "Где хранится история"},
                                                          {SettingsPage::Hotkeys, "Сочетания клавиш"}, {SettingsPage::Privacy, "Пароли"},
                                                          {SettingsPage::Appearance, firstPart}};
        for (const auto& [page, part] : pages) {
            INFO(part.toStdString());
            test.clip->openSettings({}, page);
            REQUIRE(QTest::qWaitForWindowActive(test.clip->settingsWindow()));
            QTest::keyClick(QApplication::focusWidget() ? QApplication::focusWidget() : test.clip->settingsWindow(), Qt::Key_F1);
            CHECK(test.shows(part));
        }
        CHECK_FALSE(test.clip->window().isVisible());
    }
    SECTION("not from a dialog")
    {
        const ClipWithHelp test;
        test.clip->openSettings({}, SettingsPage::History);
        REQUIRE(QTest::qWaitForWindowActive(test.clip->settingsWindow()));
        auto* deletion = test.clip->settingsWindow()->findChild<QPushButton*>("deleteAll");
        REQUIRE(eventually([&] { return deletion->isEnabled(); }));
        deletion->click();
        REQUIRE(eventually([] { return QApplication::activeModalWidget(); }));
        QTest::keyClick(QApplication::activeModalWidget(), Qt::Key_F1);
        QTest::qWait(100);
        CHECK(QApplication::activeModalWidget());
        CHECK(ClipWithHelp::windows() == 0);
        QApplication::activeModalWidget()->close();
    }
    SECTION("from the messages")
    {
        RecordingWindow test;
        test.open();
        test.connectRecorder();
        QStringList wanted;
        QObject::connect(test.window.get(), &MainWindow::helpWanted, [&](const QString& part) { wanted << part; });
        test.recorder->send(handover::Problem{handover::ProblemKind::TooLarge, 1});
        REQUIRE(eventually([&] { return test.child("unrecorded")->isVisible(); }));
        CHECK(test.child<QPushButton>("unrecordedButton")->text() == u"Подробнее");
        test.click("unrecordedButton");
        CHECK(test.child("unrecorded")->isVisible());

        PlayedPaste played;
        played.desktop.where = PasteDesktop::Access::Refused;
        test.window->attach(played.desktop, played.paste);
        played.desktop.tellChange();
        REQUIRE(eventually([&] { return test.child("pasteRefused")->isVisible(); }));
        CHECK(test.child<QPushButton>("pasteRefusedButton")->text() == u"Подробнее");
        test.click("pasteRefusedButton");
        CHECK(test.child("pasteRefused")->isVisible());
        CHECK(wanted == QStringList{"not-recorded", "not-pasted"});
        test.window.reset(); // before what the test plays
    }
}

TEST_CASE("Help is open already")
{
    const ClipWithHelp test;
    test.pressInMain(Qt::Key_F1);
    REQUIRE(test.shows("Что умеет Clip"));
    const HelpWindow* const window = test.clip->helpWindow();
    test.clip->helpWindow()->resize(window->minimumSize());
    test.clip->helpWindow()->showPart("keys");
    QScrollBar* bar = test.text()->verticalScrollBar();
    bar->setValue(bar->maximum() / 2);
    const int place = bar->value();
    REQUIRE(place > 0);
    test.toMain();
    test.pressInMain(Qt::Key_F1);
    CHECK(test.shows("Сочетания клавиш"));
    CHECK(bar->value() == place);

    test.clip->helpWindow()->showMinimized();
    test.toMain();
    emit test.clip->window().helpWanted("not-recorded"); // as the button of the message
    CHECK(test.shows("Почему записи нет в истории"));
    CHECK_FALSE(window->isMinimized());
    test.toMain();
    emit test.clip->window().helpWanted("not-pasted");
    CHECK(test.shows("Почему запись не вставилась"));
    CHECK(test.clip->helpWindow() == window);

    test.clip->quit();
    CHECK(eventually([&] { return !test.clip->helpWindow(); }));
}

TEST_CASE("Version in the menu")
{
    OtherProgram asked(CLIP_PROGRAM, {"--version"});
    REQUIRE(asked.wait() == 0);
    const QString version = QString::fromUtf8(asked.output()).trimmed().section(' ', 1);
    REQUIRE_FALSE(version.isEmpty());
    const ClipWithHelp test;
    CHECK(test.choose("about") == "О программе Clip " + version);
    CHECK(test.shows("О программе"));
    const QString text = test.text()->toPlainText();
    for (const QString& words : {"Clip " + version, QString("Copyright (c) 2026 Pet Projects DevLab"), QString("MIT"), QString("GPL версии 2 или новее")}) {
        INFO(words.toStdString());
        CHECK(text.contains(words));
    }
}
