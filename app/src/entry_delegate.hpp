#pragma once

#include "theme.hpp"

#include <QListView>
#include <QTimer>
#include <QStyledItemDelegate>

namespace clip::app {

class EntryList;
class ProgramIcons;

struct RowStyle {
    Density density = Density::Spacious;
    bool hasKeys = false; // a column at the end for the keys that choose the rows
    bool hasDetails = true; // time, program and the like; what is said about missing files stays
    bool isEven = false;    // every row as high as one with a picture
};

// Draws the rows: the heading of a group as the top of its first row, icon, title with marked matches, details.
class EntryDelegate : public QStyledItemDelegate {
    Q_OBJECT
public:
    explicit EntryDelegate(const Look& look, QObject* parent = nullptr);

    void setLook(const Look& look);
    void setStyle(const RowStyle& style);
    void set(const Look& look, const RowStyle& style); // both, with the rows laid out only once
    void setIcons(ProgramIcons& icons) { m_icons = &icons; }
    // Alt+1 to Alt+0 stand on so many rows from this one on. With 0 none are drawn, but their place stays free.
    void setKeyRows(int first, int count);
    QSizeF pictureSize() const; // how large a thumbnail is at most, without its border
    int rowHeight() const { return m_rowHeight; } // of a text, without a heading; with `isEven` of every row
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override;

private:
    struct Measures { // before scaling
        int row;
        int lowRow;  // without details
        int highRow; // with a picture or files, also without details, so that nothing moves when a file turns out to be missing
        int air;     // above and below the two lines together
        int lowAir;  // above and below the title alone
        QSize symbol;
        int sheet; // of a file
    };
    const Measures& measures() const;
    void drawSymbol(QPainter& painter, const QRect& area, const EntryList& list, int row) const;
    void drawKey(QPainter& painter, const QRect& column, int digit) const;

    Look m_look;
    RowStyle m_style;
    int m_firstKeyRow = 0;
    int m_keyRows = 0;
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

    // Whether rested() is still to come.
    bool isRestAwaited() const { return m_rest.isActive(); }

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
