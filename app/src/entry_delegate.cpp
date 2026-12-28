#include "entry_delegate.hpp"
#include "entry_list.hpp"
#include "marked_text.hpp"
#include "program_icons.hpp"

#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>

#include <cmath>

namespace clip::app {

EntryDelegate::EntryDelegate(const Look& look, QObject* parent) : QStyledItemDelegate(parent), m_look(look)
{
    setLook(look);
}

const EntryDelegate::Measures& EntryDelegate::measures() const
{
    static constexpr Measures spacious{50, 40, 64, 10, 10, {76, 52}, 34}, compact{44, 30, 44, 2, 4, {56, 38}, 29};
    return m_style.density == Density::Compact ? compact : spacious;
}

QSizeF EntryDelegate::pictureSize() const
{
    // The border is one pixel wide in every size.
    return QSizeF(m_look.px(measures().symbol.width()) - 2, m_look.px(measures().symbol.height()) - 2);
}

void EntryDelegate::setStyle(const RowStyle& style)
{
    set(m_look, style);
}

void EntryDelegate::set(const Look& look, const RowStyle& style)
{
    m_style = style;
    setLook(look);
}

void EntryDelegate::setKeyRows(int first, int count)
{
    m_firstKeyRow = first;
    m_keyRows = count;
}

void EntryDelegate::setLook(const Look& look)
{
    m_look = look;
    const auto height = [&](double size, QFont::Weight weight) { return QFontMetrics(look.font(size, weight)).height(); };
    m_headingHeight = look.px(10) + height(13, QFont::DemiBold) + look.px(4);
    const int title = height(15, QFont::Normal), both = title + height(13, QFont::Normal) + look.px(measures().air);
    m_highRowHeight = std::max(look.px(measures().highRow), both);
    m_rowHeight = m_style.isEven ? m_highRowHeight
        : m_style.hasDetails     ? std::max(look.px(measures().row), both)
                                 : std::max(look.px(measures().lowRow), title + look.px(measures().lowAir));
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
        const double radius = m_look.px(5), scale = painter.deviceTransform().m11();
        const auto inRaster = [&](QRectF place) {
            const QPointF corner = painter.deviceTransform().map(place.topLeft());
            return place.translated(QPointF(std::round(corner.x()) - corner.x(), std::round(corner.y()) - corner.y()) / scale);
        };
        const QRectF frame = inRaster(centred(m_look.px(measures().symbol.width()), m_look.px(measures().symbol.height())));
        QPainterPath shape;
        shape.addRoundedRect(frame, radius, radius);
        painter.save();
        painter.setClipPath(shape, Qt::IntersectClip);
        painter.fillRect(frame, m_look.colours().side);
        // One pixel of the picture for one of the screen, exactly in their raster.
        QSizeF size = QSizeF(picture->size()) / scale;
        if (const QSizeF most = frame.size() - QSizeF(2, 2); size.width() > most.width() + 1 || size.height() > most.height() + 1)
            size.scale(most, Qt::KeepAspectRatio); // made for another scaling of the screen; the right one follows
        QRectF place({}, size);
        place.moveCenter(frame.center());
        place = inRaster(place);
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
    QList<DrawnFile> drawn;
    for (qsizetype i = 0; i < std::min(entry.fileCount, 2); ++i)
        drawn << DrawnFile{rowFileType(entry, files, i), files && files->now.value(i).state == FileState::NotFound};
    drawFiles(painter, QRectF(area).center(), m_look.px(measures().sheet), drawn, m_look.font(13));
}

void EntryDelegate::drawKey(QPainter& painter, const QRect& column, int digit) const
{
    const QFont font = m_look.font(12), strong = m_look.font(12, QFont::DemiBold);
    const QString modifier = QStringLiteral("Alt+"), key = QString::number(digit);
    const int height = std::max(m_look.px(20), QFontMetrics(strong).height() + m_look.px(2));
    const QRect cap(column.left(), column.top() + (column.height() - height) / 2, column.width(), height);
    painter.setPen(QPen(m_look.colours().line, 1));
    painter.setBrush(m_look.colours().field);
    painter.drawRoundedRect(QRectF(cap).adjusted(0.5, 0.5, -0.5, -0.5), m_look.px(5), m_look.px(5));
    const int before = QFontMetrics(font).horizontalAdvance(modifier);
    QRect text = cap;
    text.setLeft(cap.left() + (cap.width() - before - QFontMetrics(strong).horizontalAdvance(key)) / 2);
    painter.setFont(font);
    painter.setPen(m_look.colours().mute);
    painter.drawText(text, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, modifier);
    text.setLeft(text.left() + before);
    painter.setFont(strong);
    painter.setPen(m_look.colours().ink);
    painter.drawText(text, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, key);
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
    const QRect symbol(row.left() + px(14), row.top(), px(measures().symbol.width()), row.height());
    drawSymbol(*painter, symbol, list, index.row());
    QRect texts(symbol.right() + 1 + px(12), row.top(), 0, row.height());
    texts.setRight(row.right() - px(14));
    if (m_style.hasKeys) {
        const int width = px(46), key = index.row() - m_firstKeyRow;
        if (key >= 0 && key < m_keyRows)
            drawKey(*painter, QRect(texts.right() + 1 - width, row.top(), width, row.height()), (key + 1) % 10);
        texts.setRight(texts.right() - width - px(12));
    }
    if (entry.pinned) {
        const int pinSize = px(16);
        icon(Icon::Pin, colours.ink)
            .paint(painter, texts.right() - pinSize, row.top() + (row.height() - pinSize) / 2, pinSize, pinSize);
        texts.setRight(texts.right() - pinSize - px(12));
    }

    const QFont titleFont = m_look.font(15), detailsFont = m_look.font(13);
    const int titleHeight = QFontMetrics(titleFont).height(), detailsHeight = QFontMetrics(detailsFont).height();
    const QString state = index.data(EntryList::StateRole).toString();
    const bool hasSecondLine = m_style.hasDetails || !state.isEmpty();
    const int top = row.top() + (row.height() - titleHeight - (hasSecondLine ? detailsHeight : 0)) / 2;
    const RowFiles* files = list.files(index.row());
    const bool isGone = files && !files->now.isEmpty() && files->count(FileState::NotFound) == files->now.size();
    drawMarkedLine(*painter, QRect(texts.left(), top, texts.width(), titleHeight), index.data(Qt::DisplayRole).toString(),
              list.words(), titleFont, colours, isGone ? colours.mute : colours.ink);
    QRect line(texts.left(), top + titleHeight, texts.width(), detailsHeight);
    const auto write = [&](const QString& text, const QFont& font, const QColor& colour) {
        if (line.width() <= 0)
            return;
        const QFontMetrics metrics(font);
        const QString shown = metrics.elidedText(text, Qt::ElideRight, line.width());
        painter->setFont(font);
        painter->setPen(colour);
        painter->drawText(line, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, shown);
        line.setLeft(line.left() + metrics.horizontalAdvance(shown));
    };
    if (!state.isEmpty())
        write(state, m_look.font(13, QFont::DemiBold), colours.later);
    if (!m_style.hasDetails) {
        painter->restore();
        return;
    }
    const RowDetails details = list.details(index.row());
    const QString separator = QStringLiteral(" · ");
    const QString before = (state.isEmpty() ? QString() : separator) + details.time + separator;
    write(before, detailsFont, colours.mute);
    if (const int size = px(14); m_icons && entry.program && line.width() > size + px(5)) {
        m_icons->draw(*painter, QRectF(line.left(), line.top() + (line.height() - size) / 2, size, size), *entry.program, colours.mute);
        line.setLeft(line.left() + size + px(5));
    }
    write(joined({details.program, details.rest}), detailsFont, colours.mute);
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
