#include "entry_delegate.hpp"
#include "entry_list.hpp"

#include "clip/text_match.hpp"

#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QTextLayout>

namespace clip::app {

namespace {

// Draws one line, cut with an ellipsis where it does not fit.
void drawTitle(QPainter& painter, const QRect& area, const QString& title, const QString& words, const QFont& font,
               const Colours& colours)
{
    const QString shown = QFontMetrics(font).elidedText(title, Qt::ElideRight, area.width());
    QTextLayout layout(shown, font, painter.device());
    QTextOption option(Qt::AlignLeft | Qt::AlignAbsolute);
    option.setWrapMode(QTextOption::NoWrap);
    layout.setTextOption(option);
    // Marked by the whole title, so that a word that is cut off keeps the mark on what is left of it.
    const qsizetype visible = shown == title ? title.size() : shown.size() - 1;
    QList<QTextLayout::FormatRange> marks;
    QTextCharFormat mark;
    mark.setBackground(colours.mark);
    for (const Match& match : matches(title, words)) {
        if (match.start < visible)
            marks << QTextLayout::FormatRange{static_cast<int>(match.start), static_cast<int>(std::min(match.length, visible - match.start)), mark};
    }
    layout.setFormats(marks);
    layout.beginLayout();
    QTextLine line = layout.createLine();
    line.setLineWidth(area.width());
    layout.endLayout();
    painter.setPen(colours.ink);
    layout.draw(&painter, QPointF(area.left(), area.top() + (area.height() - line.height()) / 2));
}

} // namespace

EntryDelegate::EntryDelegate(const Look& look, QObject* parent) : QStyledItemDelegate(parent), m_look(look)
{
    setLook(look);
}

void EntryDelegate::setLook(const Look& look)
{
    m_look = look;
    const auto height = [&](double size, QFont::Weight weight) { return QFontMetrics(look.font(size, weight)).height(); };
    m_headingHeight = look.px(10) + height(13, QFont::DemiBold) + look.px(4);
    m_rowHeight = std::max(look.px(50), height(15, QFont::Normal) + height(13, QFont::Normal) + look.px(10));
    emit sizeHintChanged({});
}

QSize EntryDelegate::sizeHint(const QStyleOptionViewItem&, const QModelIndex& index) const
{
    const bool hasHeading = !index.data(EntryList::HeadingRole).toString().isEmpty();
    return {1, m_rowHeight + (hasHeading ? m_headingHeight : 0)};
}

void EntryDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const
{
    const Colours& colours = m_look.colours();
    const auto px = [&](double size) { return m_look.px(size); };
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);

    QRect row = option.rect;
    if (const QString heading = index.data(EntryList::HeadingRole).toString(); !heading.isEmpty()) {
        const QRect area(row.left() + px(16), row.top() + px(10), row.width() - px(32), m_headingHeight - px(14));
        painter->setFont(m_look.font(13, QFont::DemiBold));
        painter->setPen(colours.mute);
        painter->drawText(area, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, heading);
        row.setTop(row.top() + m_headingHeight);
    }

    row.adjust(px(6), 0, -px(6), 0);
    const bool hasFocus = option.state.testFlag(QStyle::State_HasFocus);
    if (option.state.testFlag(QStyle::State_Selected)) {
        const QRectF area = hasFocus ? QRectF(row).adjusted(3, 3, -3, -3) : QRectF(row);
        QPainterPath shape;
        shape.addRoundedRect(area, px(8), px(8));
        painter->setClipPath(shape);
        painter->fillRect(area, colours.accbg);
        painter->fillRect(QRectF(area.left(), area.top(), 3, area.height()), colours.acc);
        painter->setClipping(false);
    }
    if (hasFocus) {
        painter->setPen(QPen(colours.acc, 2));
        painter->setBrush(Qt::NoBrush);
        painter->drawRoundedRect(QRectF(row).adjusted(1, 1, -1, -1), px(8), px(8));
    }

    const auto& list = *static_cast<const EntryList*>(index.model());
    const EntrySummary& entry = list.at(index.row());
    const int iconSize = px(18);
    icon(rowIcon(entry), colours.ink)
        .paint(painter, row.left() + px(14), row.top() + (row.height() - iconSize) / 2, iconSize, iconSize);
    QRect texts(row.left() + px(14) + iconSize + px(12), row.top(), 0, row.height());
    texts.setRight(row.right() - px(14));
    if (entry.pinned) {
        const int pinSize = px(16);
        icon(Icon::Pin, colours.ink)
            .paint(painter, texts.right() - pinSize, row.top() + (row.height() - pinSize) / 2, pinSize, pinSize);
        texts.setRight(texts.right() - pinSize - px(12));
    }

    const QFont titleFont = m_look.font(15), detailsFont = m_look.font(13);
    const int titleHeight = QFontMetrics(titleFont).height(), detailsHeight = QFontMetrics(detailsFont).height();
    const int top = row.top() + (row.height() - titleHeight - detailsHeight) / 2;
    drawTitle(*painter, QRect(texts.left(), top, texts.width(), titleHeight), index.data(Qt::DisplayRole).toString(),
              list.words(), titleFont, colours);
    painter->setFont(detailsFont);
    painter->setPen(colours.mute);
    const QString details = QFontMetrics(detailsFont)
                                .elidedText(index.data(EntryList::DetailsRole).toString(), Qt::ElideRight, texts.width());
    painter->drawText(QRect(texts.left(), top + titleHeight, texts.width(), detailsHeight),
                      Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, details);
    painter->restore();
}

EntryView::EntryView(QWidget* parent) : QListView(parent)
{
    setFrameShape(QFrame::NoFrame);
    setSelectionMode(SingleSelection);
    setEditTriggers(NoEditTriggers);
    setVerticalScrollMode(ScrollPerPixel);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setResizeMode(Adjust); // the width of the rows follows the view
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, &EntryView::checkEnd);
}

void EntryView::updateGeometries()
{
    // Called after every new layout of the rows.
    QListView::updateGeometries();
    checkEnd();
}

void EntryView::checkEnd()
{
    if (!model())
        return;
    const int rows = model()->rowCount();
    const QModelIndex last = indexAt(QPoint(viewport()->width() / 2, viewport()->height() - 1));
    if (rows > 0 && rows - 1 - (last.isValid() ? last.row() : rows - 1) < 50)
        emit moreNeeded();
}

} // namespace clip::app
