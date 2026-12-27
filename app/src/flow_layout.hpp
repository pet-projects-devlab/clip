#pragma once

#include <QLayout>

namespace clip::app {

// Puts widgets side by side, and into further rows where they do not fit.
class FlowLayout : public QLayout {
public:
    explicit FlowLayout(int gap) { setSpacing(gap); }
    ~FlowLayout() override { qDeleteAll(m_items); }

    void addItem(QLayoutItem* item) override { m_items << item; }
    int count() const override { return static_cast<int>(m_items.size()); }
    QLayoutItem* itemAt(int index) const override { return m_items.value(index); }
    QLayoutItem* takeAt(int index) override { return index >= 0 && index < m_items.size() ? m_items.takeAt(index) : nullptr; }

    Qt::Orientations expandingDirections() const override { return {}; }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override { return arrange({0, 0, width, 0}, false); }
    QSize sizeHint() const override;
    QSize minimumSize() const override;
    void setGeometry(const QRect& area) override;

private:
    int arrange(const QRect& area, bool isReal) const; // gives the height

    QList<QLayoutItem*> m_items;
};

} // namespace clip::app
