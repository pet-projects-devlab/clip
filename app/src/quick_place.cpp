#include "quick_place.hpp"
#include "held_keys.hpp"

#include <KWindowInfo>
#include <KX11Extras>
#include <LayerShellQt/Window>

#include <QCursor>
#include <QGuiApplication>
#include <QScreen>
#include <QWidget>
#include <QWindow>

#include <algorithm>

namespace clip::app {

namespace {

QScreen* screenOnX11()
{
    const QList<QScreen*> screens = QGuiApplication::screens();
    if (const WId active = KX11Extras::activeWindow()) {
        QList<QRect> areas;
        for (const QScreen* screen : screens) // Qt scales the size of a screen, but not its place
            areas << QRect(screen->geometry().topLeft(), (QSizeF(screen->geometry().size()) * screen->devicePixelRatio()).toSize());
        const KWindowInfo info(active, NET::WMFrameExtents | NET::WMGeometry);
        if (const qsizetype found = info.valid() ? QuickPlace::screenOf(info.frameGeometry(), areas) : -1; found >= 0)
            return screens[found];
    }
    QScreen* atPointer = QGuiApplication::screenAt(QCursor::pos());
    return atPointer ? atPointer : QGuiApplication::primaryScreen();
}

} // namespace

qsizetype QuickPlace::screenOf(const QRect& window, const QList<QRect>& screens)
{
    const auto found = std::ranges::find_if(screens, [&](const QRect& screen) { return screen.contains(window.center()); });
    return found == screens.end() ? -1 : found - screens.begin();
}

QuickPlace::Kind QuickPlace::kindOfDesktop()
{
    if (QGuiApplication::platformName() == u"xcb")
        return Kind::X11;
    const QByteArrayList desktops = qgetenv("XDG_CURRENT_DESKTOP").split(':');
    if (QGuiApplication::platformName() != u"wayland")
        return Kind::Other;
    return desktops.contains("KDE") ? Kind::Layer : desktops.contains("GNOME") ? Kind::Gnome : Kind::Other;
}

QuickPlace::QuickPlace(QWidget& window)
    : m_window(window), m_kind(kindOfDesktop())
{
    if (m_kind == Kind::X11)
        window.setAttribute(Qt::WA_X11NetWmWindowTypeDialog);
}

void QuickPlace::look()
{
    if (m_kind == Kind::X11) {
        QScreen* screen = screenOnX11();
        m_window.setScreen(screen);
        m_screen = screen->geometry();
        m_isTransparent = KX11Extras::compositingActive();
        return;
    }
    m_screen = m_window.screen()->geometry();
    if (m_kind == Kind::Layer || m_kind == Kind::Gnome) { // the desktop chooses the screen, and says which only afterwards
        for (const QScreen* screen : QGuiApplication::screens())
            m_screen.setSize(m_screen.size().boundedTo(screen->size()));
    }
}

void QuickPlace::show(bool isBrought)
{
    if (isBrought) {
        m_window.show();
        return;
    }
    if (m_kind == Kind::Layer) {
        // Closing has destroyed what belongs to the desktop. LayerShellQt 6.3 does not notice, and what is made anew would
        // be an ordinary window with an entry in the taskbar. So it has to begin anew, too.
        if (QWindow* closed = m_window.windowHandle(); closed && !closed->handle())
            delete LayerShellQt::Window::get(closed);
        m_window.winId(); // makes the QWindow, and what belongs to the desktop
        auto* layer = LayerShellQt::Window::get(m_window.windowHandle());
        layer->setLayer(LayerShellQt::Window::LayerTop);
        layer->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityOnDemand);
        layer->setAnchors({}); // so it stands in the middle
        QT_WARNING_PUSH
        QT_WARNING_DISABLE_DEPRECATED // newer versions have another name for it, older ones only this
        layer->setScreenConfiguration(LayerShellQt::Window::ScreenFromCompositor);
        QT_WARNING_POP
        layer->setScope(QStringLiteral("clip-quick"));
        m_window.show();
        return;
    }
    m_window.move(m_screen.center() - QPoint(m_window.width(), m_window.height()) / 2);
    if (m_kind == Kind::X11)
        KX11Extras::setState(m_window.winId(), NET::SkipTaskbar | NET::SkipPager | NET::KeepAbove);
    m_window.show();
    m_window.raise();
    m_window.activateWindow();
    if (m_kind == Kind::X11)
        KX11Extras::forceActiveWindow(m_window.winId());
}

bool QuickPlace::isStillDown(quint32 scanCode) const
{
    return m_kind == Kind::X11 && isKeyDownOnX11(scanCode);
}

} // namespace clip::app
