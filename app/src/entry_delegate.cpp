#include "entry_delegate.hpp"
#include "entry_list.hpp"

#include "clip/text_match.hpp"

#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QTextLayout>

#include <cmath>

namespace clip::app {

namespace {

// Draws one line, cut with an ellipsis where it does not fit.
void drawTitle(QPainter& painter, const QRect& area, const QString& title, const QString& words, const QFont& font,
               const Colours& colours, const QColor& ink)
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
    painter.setPen(ink);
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
    m_highRowHeight = std::max(look.px(64), m_rowHeight);
    emit sizeHintChanged({});
}

QSize EntryDelegate::sizeHint(const QStyleOptionViewItem&, const QModelIndex& index) const
{
    const bool hasHeading = !index.data(EntryList::HeadingRole).toString().isEmpty();
    const EntryType type = static_cast<const EntryList*>(index.model())->at(index.row()).type;
    const bool isHigh = type == EntryType::Image || type == EntryType::Files;
    return {1, (isHigh ? m_highRowHeight : m_rowHeight) + (hasHeading ? m_headingHeight : 0)};
}

// A thumbnail, the types of files, or the icon of the entry, in the middle of the same place in every row.
void EntryDelegate::drawSymbol(QPainter& painter, const QRect& area, const EntryList& list, int row) const
{
    const EntrySummary& entry = list.at(row);
    const auto centred = [&](double width, double height) {
        return QRectF(area.left() + (area.width() - width) / 2, area.top() + (area.height() - height) / 2, width, height);
    };
    if (const QPixmap* picture = list.picture(row)) {
        const QRectF frame = centred(m_look.px(76), m_look.px(52));
        const double radius = m_look.px(5), scale = painter.deviceTransform().m11();
        QPainterPath shape;
        shape.addRoundedRect(frame, radius, radius);
        painter.save();
        painter.setClipPath(shape, Qt::IntersectClip);
        painter.fillRect(frame, m_look.colours().side);
        // One pixel of the picture for one of the screen, exactly in their raster.
        QSizeF size = QSizeF(picture->size()) / scale;
        if (const QSizeF most = frame.size() - QSizeF(2, 2); size.width() > most.width() + 1 || size.height() > most.height() + 1)
            size.scale(most, Qt::KeepAspectRatio); // made for another scaling of the screen; the right one follows
        QRectF place = centred(size.width(), size.height());
        const QPointF corner = painter.deviceTransform().map(place.topLeft());
        place.translate(QPointF(std::round(corner.x()) - corner.x(), std::round(corner.y()) - corner.y()) / scale);
        if (picture->hasAlphaChannel())
            drawChequered(painter, place, m_look.px(8));
        painter.drawPixmap(place, *picture, QRectF(picture->rect()));
        painter.restore();
        painter.setPen(QPen(m_look.colours().line, 1));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(frame.adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
        return;
    }
    if (entry.type != EntryType::Files) {
        const int size = m_look.px(18);
        icon(rowIcon(entry), m_look.colours().ink).paint(&painter, centred(size, size).toAlignedRect());
        return;
    }
    const RowFiles* files = list.files(row);
    const auto draw = [&](qsizetype number, QRectF place) {
        const FileType type = rowFileType(entry, files, number);
        if (type.isFolder) { // as wide as a sheet is, in proportion
            const QSizeF size = QSizeF(m_look.px(38), m_look.px(32)) * (place.width() / m_look.px(34));
            place = QRectF(place.center() - QPointF(size.width(), size.height()) / 2, size);
        }
        painter.setOpacity(files && files->now.value(number).state == FileState::NotFound ? 0.55 : 1);
        drawFileType(painter, place, type, m_look.font(13));
        painter.setOpacity(1);
    };
    if (entry.fileCount == 1) {
        draw(0, centred(m_look.px(34), m_look.px(34) * 1.25));
        return;
    }
    // The first in front at the left and lower, the second behind it.
    const double width = m_look.px(28), height = width * 1.25, lower = m_look.px(7), further = m_look.px(14);
    const QRectF both = centred(width + further, height + lower);
    draw(1, QRectF(both.left() + further, both.top(), width, height));
    draw(0, QRectF(both.left(), both.top() + lower, width, height));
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
    const QRect symbol(row.left() + px(14), row.top(), px(76), row.height());
    drawSymbol(*painter, symbol, list, index.row());
    QRect texts(symbol.right() + 1 + px(12), row.top(), 0, row.height());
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
    const RowFiles* files = list.files(index.row());
    const bool isGone = files && !files->now.isEmpty() && files->count(FileState::NotFound) == files->now.size();
    drawTitle(*painter, QRect(texts.left(), top, texts.width(), titleHeight), index.data(Qt::DisplayRole).toString(),
              list.words(), titleFont, colours, isGone ? colours.mute : colours.ink);
    QRect line(texts.left(), top + titleHeight, texts.width(), detailsHeight);
    const auto write = [&](const QString& text, const QFont& font, const QColor& colour) {
        const QFontMetrics metrics(font);
        const QString shown = metrics.elidedText(text, Qt::ElideRight, line.width());
        painter->setFont(font);
        painter->setPen(colour);
        painter->drawText(line, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, shown);
        line.setLeft(line.left() + metrics.horizontalAdvance(shown));
    };
    QString details = index.data(EntryList::DetailsRole).toString();
    if (const QString state = index.data(EntryList::StateRole).toString(); !state.isEmpty()) {
        write(state, m_look.font(13, QFont::DemiBold), colours.later);
        details.prepend(QStringLiteral(" · "));
    }
    if (line.width() > 0)
        write(details, detailsFont, colours.mute);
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
    m_rest.setSingleShot(true);
    m_rest.setInterval(100);
    connect(&m_rest, &QTimer::timeout, this, &EntryView::rested);
    connect(verticalScrollBar(), &QScrollBar::valueChanged, &m_rest, qOverload<>(&QTimer::start));
}

bool EntryView::event(QEvent* event)
{
    if (event->type() == QEvent::DevicePixelRatioChange || event->type() == QEvent::Show)
        m_rest.start();
    return QListView::event(event);
}

QList<int> EntryView::rowsInView() const
{
    QList<int> rows;
    if (!model() || !isVisible())
        return rows;
    const int middle = viewport()->width() / 2;
    for (QModelIndex index = indexAt({middle, 0}); index.isValid() && visualRect(index).top() < viewport()->height();
         index = index.siblingAtRow(index.row() + 1))
        rows << index.row();
    return rows;
}

void EntryView::updateGeometries()
{
    // Called after every new layout of the rows.
    QListView::updateGeometries();
    checkEnd();
    if (!m_rest.isActive()) // steady copying must not put it off for ever
        m_rest.start();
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
