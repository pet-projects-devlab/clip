#pragma once

#include "theme.hpp"

#include <QListView>
#include <QStyledItemDelegate>

namespace clip::app {

// Draws the rows: the heading of a group as the top of its first row, icon, title with marked matches, details.
class EntryDelegate : public QStyledItemDelegate {
    Q_OBJECT
public:
    explicit EntryDelegate(const Look& look, QObject* parent = nullptr);

    void setLook(const Look& look);
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override;

private:
    Look m_look;
    int m_headingHeight = 0;
    int m_rowHeight = 0;
};

class EntryView : public QListView {
    Q_OBJECT
public:
    explicit EntryView(QWidget* parent = nullptr);

    void keyboardSearch(const QString&) override {} // typing letters here must not jump about

signals:
    void moreNeeded(); // fewer than 50 loaded rows are left below

protected:
    void updateGeometries() override;

private:
    void checkEnd();
};

} // namespace clip::app
