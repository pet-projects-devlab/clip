#include "flow_layout.hpp"

namespace clip::app {

QSize FlowLayout::sizeHint() const
{
    QSize size;
    for (const QLayoutItem* item : m_items) {
        if (!item->isEmpty())
            size = {size.width() + (size.isEmpty() ? 0 : spacing()) + item->sizeHint().width(), std::max(size.height(), item->sizeHint().height())};
    }
    return size;
}

QSize FlowLayout::minimumSize() const
{
    QSize size;
    for (const QLayoutItem* item : m_items) {
        if (!item->isEmpty())
            size = size.expandedTo(item->minimumSize());
    }
    return size;
}

void FlowLayout::setGeometry(const QRect& area)
{
    QLayout::setGeometry(area);
    arrange(area, true);
}

int FlowLayout::arrange(const QRect& area, bool isReal) const
{
    int left = area.left(), top = area.top(), height = 0;
    for (QLayoutItem* item : m_items) {
        if (item->isEmpty())
            continue;
        const QSize size = item->sizeHint();
        if (left > area.left() && left + size.width() > area.left() + area.width()) {
            left = area.left();
            top += height + spacing();
            height = 0;
        }
        if (isReal)
            item->setGeometry(QRect(QPoint(left, top), size));
        left += size.width() + spacing();
        height = std::max(height, size.height());
    }
    return top + height - area.top();
}

} // namespace clip::app
