#include "held_keys.hpp"

#include <QApplication>
#include <QKeyEvent>

#include <xcb/xcb.h>

#include <cstdlib>
#include <memory>

namespace clip::app {

bool isKeyDownOnX11(quint32 scanCode)
{
    const auto* x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
    if (!x11 || scanCode > 255)
        return false;
    xcb_connection_t* connection = x11->connection();
    const std::unique_ptr<xcb_query_keymap_reply_t, decltype(&std::free)> keys(
        xcb_query_keymap_reply(connection, xcb_query_keymap(connection), nullptr), &std::free);
    return keys && (keys->keys[scanCode / 8] >> (scanCode % 8) & 1) != 0;
}

quint32 placeOf(const QKeyEvent& key)
{
    return key.nativeScanCode() != 0 ? key.nativeScanCode() : static_cast<quint32>(key.key()) | 0x8000'0000U;
}

HeldKeys::HeldKeys(QObject* parent) : QObject(parent)
{
    qApp->installEventFilter(this);
    // A key released while the keyboard goes from one window to the next is heard by neither (Qt drops it on Wayland), and
    // the program stays active all the time.
    connect(qApp, &QGuiApplication::focusWindowChanged, this, [this] { m_held.clear(); });
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state != Qt::ApplicationActive)
            m_held.clear();
    });
}

void HeldKeys::forget()
{
    m_held.clear();
    emit released();
}

bool HeldKeys::eventFilter(QObject* watched, QEvent* event)
{
    // Each key comes to the window first, once, and then to its widgets.
    if ((event->type() != QEvent::KeyPress && event->type() != QEvent::KeyRelease) || !watched->isWindowType())
        return false;
    const auto& key = *static_cast<QKeyEvent*>(event);
    if (key.isAutoRepeat())
        return false;
    if (event->type() == QEvent::KeyPress) {
        m_held.insert(placeOf(key));
    } else if (!isKeyDownOnX11(key.nativeScanCode()) && m_held.erase(placeOf(key)) > 0 && m_held.empty()) {
        // When the window has handled the release.
        QMetaObject::invokeMethod(this, [this] {
            if (m_held.empty())
                emit released();
        }, Qt::QueuedConnection);
    }
    return false;
}

} // namespace clip::app
