#include "theme.hpp"

#include <QApplication>
#include <QFontInfo>
#include <QScreen>
#include <QStyleHints>
#include <QWidget>

namespace clip::app {

const Colours& coloursOf(bool dark)
{
    static const Colours lightColours{
        .win = 0xffffff, .side = 0xeef2f0, .line = 0xd9e0dd, .ink = 0x17211e, .mute = 0x5a6964, .acc = 0x0b6e5b,
        .accbg = 0xdcefe9, .onacc = 0xffffff, .field = 0xffffff, .mark = 0xffe08a, .later = 0x8a4b08, .laterbg = 0xfdeed8};
    static const Colours darkColours{
        .win = 0x1b2220, .side = 0x151b19, .line = 0x33403c, .ink = 0xe8efec, .mute = 0xa3b3ad, .acc = 0x5fd0b5,
        .accbg = 0x22423a, .onacc = 0x0c1a16, .field = 0x232c29, .mark = 0x7a5c00, .later = 0xffc98a, .laterbg = 0x46310f};
    return dark ? darkColours : lightColours;
}

std::span<const ColourPair> colourPairs()
{
    using C = Colours;
    static constexpr ColourPair pairs[] = {
        {"ink on win", &C::ink, &C::win, false},
        {"ink on side", &C::ink, &C::side, false},
        {"ink on accbg", &C::ink, &C::accbg, false},
        {"ink on field", &C::ink, &C::field, false},
        {"ink on mark", &C::ink, &C::mark, false},
        {"ink on laterbg", &C::ink, &C::laterbg, false},
        {"mute on win", &C::mute, &C::win, false},
        {"mute on side", &C::mute, &C::side, false},
        {"mute on accbg", &C::mute, &C::accbg, false},
        {"mute on field", &C::mute, &C::field, false},
        {"onacc on acc", &C::onacc, &C::acc, false},
        {"later on laterbg", &C::later, &C::laterbg, false},
        {"acc on win", &C::acc, &C::win, false},
        {"later on win", &C::later, &C::win, false},
        {"later on accbg", &C::later, &C::accbg, false},
        {"later on side", &C::later, &C::side, false},
        {"ring on win", &C::acc, &C::win, true},
        {"ring on side", &C::acc, &C::side, true},
        {"ring on accbg", &C::acc, &C::accbg, true},
        {"ring on field", &C::acc, &C::field, true},
        {"ring on laterbg", &C::acc, &C::laterbg, true},
        {"knob on acc", &C::win, &C::acc, true},
        {"knob on mute", &C::win, &C::mute, true},
    };
    return pairs;
}

QPalette paletteOf(const Colours& colours)
{
    QPalette palette;
    const auto set = [&](std::initializer_list<QPalette::ColorRole> roles, const QColor& colour) {
        for (const QPalette::ColorRole role : roles)
            palette.setColor(role, colour);
    };
    set({QPalette::Window, QPalette::AlternateBase}, colours.win);
    set({QPalette::Base, QPalette::Button, QPalette::Light, QPalette::Midlight}, colours.field);
    set({QPalette::WindowText, QPalette::Text, QPalette::ButtonText, QPalette::BrightText, QPalette::HighlightedText,
         QPalette::ToolTipText, QPalette::Link, QPalette::LinkVisited}, colours.ink);
    set({QPalette::Highlight, QPalette::ToolTipBase}, colours.accbg);
    set({QPalette::Mid, QPalette::Dark, QPalette::Shadow}, colours.line);
    set({QPalette::PlaceholderText}, colours.mute);
    set({QPalette::Accent}, colours.acc);
    for (const QPalette::ColorRole role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
        palette.setColor(QPalette::Disabled, role, colours.mute);
    return palette;
}

namespace {

constexpr int leastFont = 9; // pixels

double factorOf(TextSize size)
{
    return size == TextSize::Small ? 0.9 : size == TextSize::Large ? 1.2 : 1;
}

} // namespace

Look::Look(bool dark, const QFont& desktopFont, TextSize size)
    : m_dark(dark), m_colours(&coloursOf(dark)), m_font(desktopFont),
      // Whole pixels, so that spaces and windows grow exactly as the text does and every size is one that a desktop can ask for too.
      m_scale(qRound(std::max(QFontInfo(desktopFont).pixelSize(), 8) * factorOf(size)) / 15.0)
{
}

QFont Look::font(double size, QFont::Weight weight) const
{
    QFont font = m_font;
    font.setPixelSize(std::max(px(size), leastFont));
    font.setWeight(weight);
    return font;
}

QString styleSheetOf(const Look& look)
{
    const Colours& c = look.colours();
    return QStringLiteral(R"(
        QSplitter::handle { width: 4px; background: %1; border-left: 1px solid %2; }
        QMenu { background: %3; color: %4; border: 1px solid %2; padding: %6px; font-size: %10px; }
        QMenu::item { padding: %6px %8px %6px %7px; border-radius: %6px; }
        QMenu::item:selected { background: %5; }
        QToolTip { background: %3; color: %4; border: 1px solid %2; padding: %6px; font-size: %10px; }
        QScrollBar { background: transparent; border: none; margin: 0; }
        QScrollBar:vertical { width: %7px; }
        QScrollBar:horizontal { height: %7px; }
        QScrollBar::handle { background: %2; border-radius: 3px; margin: 3px; }
        QScrollBar::handle:hover { background: %9; }
        QScrollBar::handle:vertical { min-height: %8px; }
        QScrollBar::handle:horizontal { min-width: %8px; }
        QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
        QScrollBar::add-page, QScrollBar::sub-page { background: none; }
    )").arg(c.win.name(), c.line.name(), c.field.name(), c.ink.name(), c.accbg.name(), QString::number(look.px(5)),
            QString::number(look.px(12)), QString::number(look.px(28)), c.mute.name(),
            QString::number(look.font(15).pixelSize()));
}

QSize leastWindowSize(const Look& look, double width, double height, QSize room)
{
    return QSize(look.px(width), look.px(height)).boundedTo(room);
}

QSize roomFor(const QWidget& window)
{
    constexpr int titleBar = 32; // as long as the desktop has not said how high it is
    QSize frame = window.frameGeometry().size() - window.size();
    if (frame.height() == 0)
        frame.setHeight(titleBar);
    return window.screen()->availableGeometry().size() - frame;
}

void AppearanceSource::followDesktop()
{
    const QStyleHints* desktop = QGuiApplication::styleHints();
    connect(desktop, &QStyleHints::colorSchemeChanged, this, &AppearanceSource::set);
    set(desktop->colorScheme());
}

bool AppearanceSource::isDark() const
{
    return m_chosen.theme == Theme::System ? m_scheme == Qt::ColorScheme::Dark : m_chosen.theme == Theme::Dark;
}

Look AppearanceSource::look() const
{
    return Look(isDark(), QApplication::font(), m_chosen.textSize);
}

void AppearanceSource::set(Qt::ColorScheme scheme)
{
    const bool wasDark = isDark();
    m_scheme = scheme;
    if (isDark() != wasDark)
        emit changed();
}

void AppearanceSource::choose(const Appearance& appearance)
{
    if (appearance == m_chosen)
        return;
    m_chosen = appearance;
    emit changed();
}

} // namespace clip::app
