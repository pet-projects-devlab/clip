#pragma once

#include <QColor>
#include <QFont>
#include <QPalette>

#include <span>

namespace clip::app {

// The colours of the approved mockups. Everything in the window takes its colours from here.
struct Colours {
    QColor win;     // list and preview background
    QColor side;    // status bar
    QColor line;    // borders and separators, decoration only
    QColor ink;     // text, icons
    QColor mute;    // second lines, headings, placeholder
    QColor acc;     // main button, focus ring, border of a chosen chip
    QColor accbg;   // selected row, chosen chip, notices
    QColor onacc;   // text on `acc`
    QColor field;   // search field, buttons, preview
    QColor mark;    // matches
    QColor later;   // text of warnings
    QColor laterbg; // background of warnings
};

const Colours& coloursOf(bool dark);

// Which colour stands on which. A combination that is not listed here must not be used.
struct ColourPair {
    const char* name;
    QColor Colours::* front;
    QColor Colours::* back;
    bool isRing; // the focus ring needs less contrast than text
};
std::span<const ColourPair> colourPairs();

QPalette paletteOf(const Colours& colours);

// Colours and measures of the window. The mockups have a text size of 15 pixels; everything grows with the font.
class Look {
public:
    Look(bool dark, const QFont& desktopFont);

    const Colours& colours() const { return *m_colours; }
    bool isDark() const { return m_dark; }
    int px(double size) const { return qRound(size * m_scale); }
    QFont font(double size, QFont::Weight weight = QFont::Normal) const;

private:
    bool m_dark;
    const Colours* m_colours;
    QFont m_font;
    double m_scale;
};

} // namespace clip::app
