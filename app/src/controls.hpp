#pragma once

#include "icons.hpp"
#include "theme.hpp"

#include <QCheckBox>
#include <QFrame>
#include <QLabel>
#include <QMarginsF>
#include <QPointer>
#include <QPushButton>

#include <optional>

class QLayout;

namespace clip::app {

// A widget that draws itself with the colours and measures of the window.
class Themed {
public:
    virtual ~Themed() = default;
    virtual void setLook(const Look& look) = 0;
};

// Gives a widget and everything in it a look, and works out its measures again.
void applyLook(QWidget* root, const Look& look);

// Margins and spacing as in the mockups; they follow every look that `applyLook` gives. The vertical spacing is for grids,
// if it is another one.
void setMeasures(QLayout* layout, QMarginsF margins, double spacing, double verticalSpacing = -1);
// The least size in the same way; 0: none.
void setLeastSize(QWidget* widget, double width, double height);

// Room in a row, beside the spacing of its layout on both sides.
class Gap : public QWidget, public Themed {
    Q_OBJECT
public:
    explicit Gap(double width, QWidget* parent = nullptr);
    void setLook(const Look& look) override { setFixedWidth(look.px(m_width)); }

private:
    const double m_width;
};

// All buttons of the window: the main one, ordinary ones, filter chips and those with only an icon.
class Button : public QPushButton, public Themed {
    Q_OBJECT
public:
    // Warning: what cannot be undone. Item: in the list of pages at the side.
    enum class Kind { Main, Normal, Chip, IconOnly, Warning, Item };

    Button(Kind kind, const QString& name, QWidget* parent = nullptr);

    void setLabel(const QString& label);
    void setSymbol(Icon symbol) { m_symbol = symbol; }
    void setTrailingSymbol(Icon symbol) { m_trailing = symbol; }
    void setWidth(double width) { m_width = width; } // at least; then the label stands at the left and the trailing symbol at the right
    void setKey(const QString& key); // that does the same
    const QString& key() const { return m_key; }

    // It does nothing for a moment and looks like that, but keeps the keyboard focus, which a disabled one would lose.
    void setWaiting(bool waiting);

    bool isWholeLabelShown() const { return shownLabel() == m_label; }
    bool isRound() const { return m_kind == Kind::Chip; }

    void setLook(const Look& look) override;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent*) override;
    void keyPressEvent(QKeyEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;

private:
    QFont labelFont() const;
    QString shownLabel() const;
    int contentWidth() const;

    const Kind m_kind;
    Look m_look;
    QString m_label;
    std::optional<Icon> m_symbol;
    std::optional<Icon> m_trailing;
    QString m_key;
    double m_width = 0;
    bool m_isWaiting = false;
};

// On or off, at once. A check box, so that it is read aloud as one; the name has to be set.
class Switch : public QCheckBox, public Themed {
    Q_OBJECT
public:
    explicit Switch(const QString& name, QWidget* parent = nullptr);
    void setLook(const Look& look) override;
    QSize sizeHint() const override { return {m_look.px(42), m_look.px(24)}; }
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent*) override;
    bool hitButton(const QPoint& position) const override { return rect().contains(position); }

private:
    Look m_look;
};

// The picture of a key, for hints.
class KeyCap : public QWidget, public Themed {
    Q_OBJECT
public:
    explicit KeyCap(const QString& key, QWidget* parent = nullptr);
    void setLook(const Look& look) override;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

    static QSize sizeOf(const QString& key, const Look& look);
    static void draw(QPainter& painter, const QRect& area, const QString& key, const Look& look);

protected:
    void paintEvent(QPaintEvent*) override;

private:
    const QString m_key;
    Look m_look;
};

// A text in one of the colours; values are never taken for formatting.
class Label : public QLabel, public Themed {
    Q_OBJECT
public:
    Label(const QString& name, double size, QColor Colours::* colour, QFont::Weight weight = QFont::Normal, QWidget* parent = nullptr);
    void setColour(QColor Colours::* colour);
    // Shortens a text that does not fit instead of asking for more room; the tool tip has all of it.
    void setOneLine();
    void setLook(const Look& look) override;

protected:
    bool event(QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    const double m_size;
    QColor Colours::* m_colour;
    const QFont::Weight m_weight;
    bool m_isOneLine = false;
    Look m_look;
};

class Symbol : public QWidget, public Themed {
    Q_OBJECT
public:
    Symbol(Icon symbol, QColor Colours::* colour, double size = 18, QWidget* parent = nullptr);
    void setLook(const Look& look) override;

protected:
    void paintEvent(QPaintEvent*) override;

private:
    const Icon m_symbol;
    const double m_size;
    QColor Colours::* const m_colour;
    Look m_look;
};

// A plain area or line in one colour.
class Area : public QWidget, public Themed {
    Q_OBJECT
public:
    explicit Area(QColor Colours::* colour, QWidget* parent = nullptr);
    void setLook(const Look& look) override;

protected:
    void paintEvent(QPaintEvent*) override;

private:
    QColor Colours::* const m_colour;
    QColor m_shown;
};

// The rounded area behind facts and explanations.
class Panel : public QWidget, public Themed {
    Q_OBJECT
public:
    explicit Panel(const Look& look, QWidget* parent = nullptr);
    void setLook(const Look& look) override;

protected:
    void paintEvent(QPaintEvent*) override;

private:
    Look m_look;
};

// Surrounds the button that has the keyboard focus, or another widget with the property `wanted`. The other controls
// show the focus themselves.
class FocusRing : public QWidget, public Themed {
    Q_OBJECT
public:
    static constexpr char wanted[] = "clipFocusRing";

    explicit FocusRing(QWidget* window);
    void setLook(const Look& look) override;

protected:
    void paintEvent(QPaintEvent*) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void follow(QWidget* focused);
    void place();

    QPointer<QWidget> m_focused;
    Look m_look;
};

// A rounded frame; it shows the focus of the field inside.
class FieldFrame : public QWidget, public Themed {
    Q_OBJECT
public:
    explicit FieldFrame(QWidget* parent = nullptr);
    void setField(QWidget* field);
    void setLook(const Look& look) override;

protected:
    void paintEvent(QPaintEvent*) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    QWidget* m_field = nullptr;
    Look m_look;
};

} // namespace clip::app
