#pragma once

#include "theme.hpp"

#include <QListView>
#include <QTimer>
#include <QStyledItemDelegate>

namespace clip::app {

class EntryList;
class ProgramIcons;

// Draws the rows: the heading of a group as the top of its first row, icon, title with marked matches, details.
class EntryDelegate : public QStyledItemDelegate {
    Q_OBJECT
public:
    explicit EntryDelegate(const Look& look, QObject* parent = nullptr);

    void setLook(const Look& look);
    void setIcons(ProgramIcons& icons) { m_icons = &icons; }
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override;

private:
    void drawSymbol(QPainter& painter, const QRect& area, const EntryList& list, int row) const;

    Look m_look;
    ProgramIcons* m_icons = nullptr; // without them only the names are drawn
    int m_headingHeight = 0;
    int m_rowHeight = 0;
    int m_highRowHeight = 0; // with a picture or files
};

class EntryView : public QListView {
    Q_OBJECT
public:
    explicit EntryView(QWidget* parent = nullptr);

    QList<int> rowsInView() const; // from top to bottom

    void keyboardSearch(const QString&) override {} // typing letters here must not jump about

signals:
    void moreNeeded(); // fewer than 50 loaded rows are left below
    void rested();     // not scrolled for a moment, and the rows in view may be others than before

protected:
    bool event(QEvent* event) override;
    void updateGeometries() override;
    // Always exactly one entry, also after a click beside the rows or with Ctrl.
    QItemSelectionModel::SelectionFlags selectionCommand(const QModelIndex& index, const QEvent*) const override
    {
        return index.isValid() ? QItemSelectionModel::ClearAndSelect : QItemSelectionModel::NoUpdate;
    }

private:
    void checkEnd();

    QTimer m_rest;
};

} // namespace clip::app
