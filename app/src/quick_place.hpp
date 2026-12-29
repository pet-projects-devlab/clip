#pragma once

#include <QList>
#include <QRect>
#include <QSize>

class QWidget;

namespace clip::app {

// Where the small window opens and how it gets the keyboard: on KDE Wayland as a part of the desktop, as KRunner does
// it, on X11 as an ordinary window without a frame, elsewhere as the desktop decides.
class QuickPlace {
public:
    explicit QuickPlace(QWidget& window);

    // Finds the screen. Call it before each opening; the window must be hidden.
    void look();
    QSize screenSize() const { return m_screen.size(); }
    bool isTransparent() const { return m_isTransparent; } // else a shadow cannot be drawn

    // In the middle of that screen, with the keyboard. `isBrought`: somebody else sees to both.
    void show(bool isBrought = false);

    // X11 repeats a held key as pairs of release and press. Qt takes a release for a real one if the press has not
    // arrived yet, so the keyboard itself is asked. Elsewhere a release is always real.
    bool isStillDown(quint32 scanCode) const;

    // The screen that has the middle of a window; -1 if none has. All in pixels of X11.
    static qsizetype screenOf(const QRect& window, const QList<QRect>& screens);

private:
    enum class Kind { Layer, X11, Gnome, Other };

    static Kind kindOfDesktop();

    QWidget& m_window;
    const Kind m_kind;
    QRect m_screen;
    bool m_isTransparent = true;
};

} // namespace clip::app
