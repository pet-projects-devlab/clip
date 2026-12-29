#include "help_document.hpp"
#include "clip/text_match.hpp"
#include "controls.hpp"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QFontMetricsF>
#include <QMimeData>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextList>
#include <QTextTable>

#include <algorithm>
#include <utility>

namespace clip::app {

namespace {

constexpr QChar edge(0x202f); // a narrow space that no line breaks at: the room of a key on both sides
constexpr int widestText = 720;

const Text& nameOf(HelpDesktop desktop)
{
    static constexpr Text plasma{u"KDE Plasma", u"KDE Plasma"}, gnome{u"GNOME", u"GNOME"}, x11{u"X11", u"X11"};
    switch (desktop) {
    case HelpDesktop::Plasma: return plasma;
    case HelpDesktop::Gnome: return gnome;
    case HelpDesktop::X11: return x11;
    case HelpDesktop::Other: break;
    }
    return text::otherDesktops;
}

class Writer {
public:
    Writer(QTextDocument& document, const Look& look, const Wording& wording)
        : m_look(look), m_wording(wording), m_cursor(&document) {}

    void write(const HelpPart& part)
    {
        writeDesktops(part.desktops, 0, 0);
        QTextBlockFormat title;
        title.setHeadingLevel(1);
        title.setBottomMargin(m_look.px(14));
        begin(title, format(22, &Colours::ink, QFont::DemiBold));
        m_cursor.insertText(part.title);
        for (qsizetype i = 0; i < part.blocks.size(); ++i)
            write(part.blocks[i]);
        if (m_isEmptyBlock) { // that a box leaves behind itself
            QTextBlockFormat none;
            none.setLineHeight(1, QTextBlockFormat::FixedHeight);
            m_cursor.setBlockFormat(none);
        }
    }

private:
    QTextCharFormat format(double size, QColor Colours::* colour, QFont::Weight weight = QFont::Normal) const
    {
        QTextCharFormat result;
        result.setFont(m_look.font(size, weight));
        result.setForeground(m_look.colours().*colour);
        return result;
    }

    // One and a half times the size of the letters, in percent of what the font has by itself.
    double lineHeight() const
    {
        const QFont font = m_look.font(15);
        return std::max(100.0, 150 * font.pixelSize() / QFontMetricsF(font).height());
    }

    void begin(const QTextBlockFormat& block, const QTextCharFormat& text)
    {
        if (std::exchange(m_isEmptyBlock, false)) {
            m_cursor.setBlockFormat(block);
            m_cursor.setBlockCharFormat(text);
            m_cursor.setCharFormat(text);
        } else {
            m_cursor.insertBlock(block, text);
        }
        m_cursor.block().setUserState(-1);
    }

    void writeDesktops(const QList<HelpDesktop>& desktops, int indent, int topMargin)
    {
        if (desktops.isEmpty())
            return;
        QStringList names;
        for (const HelpDesktop desktop : desktops)
            names << m_wording(nameOf(desktop));
        QTextBlockFormat block;
        block.setLeftMargin(indent);
        block.setTopMargin(topMargin);
        begin(block, format(13, &Colours::mute));
        m_cursor.insertText(names.join(QStringLiteral(", ")));
    }

    void write(const HelpBlock& block)
    {
        using Kind = HelpBlock::Kind;
        const bool isInList = block.kind == Kind::Item || block.kind == Kind::Step;
        const int above = block.kind == Kind::Heading ? m_look.px(14) : 0;
        writeDesktops(block.desktops, isInList ? qRound(m_cursor.document()->indentWidth()) : 0, above);
        if (block.kind == Kind::Warning) {
            writeBox(block);
        } else {
            QTextBlockFormat paragraph;
            paragraph.setBottomMargin(m_look.px(6));
            if (block.kind == Kind::Heading) {
                paragraph.setHeadingLevel(2);
                paragraph.setTopMargin(block.desktops.isEmpty() ? above : 0);
                begin(paragraph, format(16, &Colours::ink, QFont::DemiBold));
            } else {
                paragraph.setLineHeight(lineHeight(), QTextBlockFormat::ProportionalHeight);
                begin(paragraph, format(15, isInList ? &Colours::mute : &Colours::ink)); // a number or dot in front has this one
            }
            if (isInList)
                putInList(block);
            writeRuns(block, block.kind == Kind::Heading ? format(16, &Colours::ink, QFont::DemiBold) : format(15, &Colours::ink));
        }
        m_lastKind = block.kind;
    }

    void putInList(const HelpBlock& block)
    {
        if (m_list && m_lastKind == block.kind && block.step != 1) {
            m_list->add(m_cursor.block());
            return;
        }
        QTextListFormat list;
        list.setStyle(block.kind == HelpBlock::Kind::Step ? QTextListFormat::ListDecimal : QTextListFormat::ListDisc);
        list.setIndent(1);
        m_list = m_cursor.createList(list);
    }

    void writeBox(const HelpBlock& block)
    {
        QTextTableFormat box;
        box.setBorder(0);
        box.setCellSpacing(0);
        box.setCellPadding(m_look.px(12));
        box.setWidth(QTextLength(QTextLength::PercentageLength, 100));
        box.setTopMargin(m_look.px(6));
        box.setBottomMargin(m_look.px(12));
        const QTextTable* table = m_cursor.insertTable(1, 1, box);
        m_cursor = table->cellAt(0, 0).firstCursorPosition();
        QTextBlockFormat paragraph;
        paragraph.setLineHeight(lineHeight(), QTextBlockFormat::ProportionalHeight);
        m_isEmptyBlock = true;
        begin(paragraph, format(15, &Colours::later));
        writeRuns(block, format(15, &Colours::later));
        // After the text: the cell shares its format with its first line. That of the table would not be drawn without a border.
        QTextTableCell cell = table->cellAt(0, 0);
        QTextCharFormat ground = cell.format();
        ground.setBackground(m_look.colours().laterbg);
        cell.setFormat(ground);
        m_cursor.setPosition(table->lastPosition() + 1);
        m_isEmptyBlock = true;
    }

    void writeRuns(const HelpBlock& block, const QTextCharFormat& plain)
    {
        m_cursor.block().setUserState(block.index);
        for (const HelpRun& run : block.runs) {
            QTextCharFormat special = plain;
            switch (run.kind) {
            case HelpRun::Kind::Plain:
            case HelpRun::Kind::Value:
                m_cursor.insertText(run.text, plain);
                break;
            case HelpRun::Kind::Name:
                special.setFontWeight(QFont::DemiBold);
                m_cursor.insertText(run.text, special);
                break;
            case HelpRun::Kind::Key:
                special.setFontWeight(QFont::DemiBold);
                special.setForeground(m_look.colours().ink);
                special.setBackground(m_look.colours().side);
                m_cursor.insertText(edge + run.text + edge, special);
                break;
            case HelpRun::Kind::Link:
                special.setAnchor(true);
                special.setAnchorHref(u'#' + run.target);
                special.setForeground(m_look.colours().acc);
                special.setFontUnderline(true);
                m_cursor.insertText(run.text, special);
                break;
            }
        }
    }

    const Look& m_look;
    const Wording& m_wording;
    QTextCursor m_cursor;
    bool m_isEmptyBlock = true; // the cursor is in a block that nothing has been written into
    QTextList* m_list = nullptr;
    HelpBlock::Kind m_lastKind = HelpBlock::Kind::Paragraph;
};

} // namespace

std::unique_ptr<QTextDocument> helpDocument(const HelpPart& part, const Look& look, const Wording& wording)
{
    auto document = std::make_unique<QTextDocument>();
    document->setUndoRedoEnabled(false);
    document->setDefaultFont(look.font(15));
    document->setDocumentMargin(0);
    document->setIndentWidth(look.px(28));
    QTextFrameFormat page = document->rootFrame()->frameFormat();
    page.setTopMargin(look.px(24));
    page.setBottomMargin(look.px(24));
    document->rootFrame()->setFrameFormat(page);
    Writer(*document, look, wording).write(part);
    return document;
}

HelpView::HelpView(QWidget* parent) : QTextBrowser(parent), m_look(false, QApplication::font())
{
    setOpenLinks(false);
    setTextInteractionFlags(Qt::TextBrowserInteraction | Qt::TextSelectableByKeyboard);
    setFrameShape(QFrame::NoFrame);
    setContextMenuPolicy(Qt::NoContextMenu);
    setProperty(FocusRing::wanted, true);
}

void HelpView::setLook(const Look& look)
{
    m_look = look;
    QPalette colours = paletteOf(look.colours());
    colours.setColor(QPalette::Base, look.colours().win);
    setPalette(colours);
    viewport()->setPalette(colours); // under a style sheet it keeps its first one
    setMargins();
}

// The lines do not get longer than one can read well, and the scroll bar stays at the edge.
void HelpView::setMargins()
{
    const int left = m_look.px(30), least = m_look.px(16), room = width() - left - m_look.px(12);
    const QMargins wanted(left, 0, std::max(least, room - m_look.px(widestText)), 0);
    if (viewportMargins() != wanted)
        setViewportMargins(wanted);
}

void HelpView::resizeEvent(QResizeEvent* event)
{
    const HelpPlace here = place();
    setMargins();
    QTextBrowser::resizeEvent(event);
    goTo(here); // the lines have got longer or shorter
}

HelpPlace HelpView::place() const
{
    const int top = verticalScrollBar()->value();
    if (top == 0)
        return {};
    const auto* layout = document()->documentLayout();
    for (QTextBlock block = document()->begin(); block.isValid(); block = block.next()) {
        const QRectF area = layout->blockBoundingRect(block);
        if (block.userState() >= 0 && area.bottom() > top)
            return {block.userState(), area.height() > 0 ? (top - area.top()) / area.height() : 0};
    }
    return {};
}

void HelpView::goTo(const HelpPlace& place)
{
    int top = 0;
    if (place.block >= 0) {
        const auto* layout = document()->documentLayout();
        for (QTextBlock block = document()->begin(); block.isValid(); block = block.next()) {
            if (block.userState() < place.block)
                continue;
            const QRectF area = layout->blockBoundingRect(block);
            top = qRound(area.top() + (block.userState() == place.block ? place.above * area.height() : 0));
            break;
        }
    }
    verticalScrollBar()->setValue(top);
}

void HelpView::mark(const QString& words)
{
    QList<ExtraSelection> marks;
    // The raw text has the same positions as the document.
    for (const Match& match : matches(document()->toRawText(), words)) {
        ExtraSelection mark;
        mark.cursor = QTextCursor(document());
        mark.cursor.setPosition(static_cast<int>(match.start));
        mark.cursor.setPosition(static_cast<int>(match.start + match.length), QTextCursor::KeepAnchor);
        mark.format.setBackground(m_look.colours().mark);
        mark.format.setForeground(m_look.colours().ink); // also on a link and in a box
        marks << mark;
    }
    setExtraSelections(marks);
}

void HelpView::goToFirstMark()
{
    verticalScrollBar()->setValue(0);
    if (extraSelections().isEmpty())
        return;
    const QRect first = cursorRect(extraSelections().constFirst().cursor);
    // Not at the very edge, so that one sees what is around it.
    if (!viewport()->rect().contains(first))
        verticalScrollBar()->setValue(first.center().y() - viewport()->height() / 2);
}

QMimeData* HelpView::createMimeDataFromSelection() const
{
    auto* data = new QMimeData;
    QString text = textCursor().selectedText().remove(edge);
    // Between lines, and around a box.
    for (const char16_t end : {u'\u2029', u'\u2028', u'\ufdd0', u'\ufdd1'})
        text.replace(QChar(end), u'\n');
    data->setText(text);
    return data;
}

} // namespace clip::app
