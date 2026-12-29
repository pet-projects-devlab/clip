#include "shortcut_hold.hpp"

#include "keyboard-shortcuts-inhibit-unstable-v1-client.h"

#include <QGuiApplication>
#include <QPointer>
#include <QWidget>
#include <QWindow>

#include <unistd.h>

#include <utility>

namespace clip::app {

class ShortcutHold::Means {
public:
    explicit Means(QWindow* window) : window(window) {}
    virtual ~Means() = default;
    const QPointer<QWindow> window;
};

// An active grab goes before those that other programs have for their hotkeys.
class ShortcutHold::X11Means : public Means {
public:
    explicit X11Means(QWindow* window) : Means(window) { window->setKeyboardGrabEnabled(true); }
    ~X11Means() override
    {
        if (window)
            window->setKeyboardGrabEnabled(false);
    }
};

// Asks the compositor to pass its shortcuts on. For that it needs the surface of the window, which Qt does not tell. But a new
// wl_keyboard is told at once which surface of the program has the keyboard.
class ShortcutHold::WaylandMeans : public Means {
public:
    explicit WaylandMeans(QWindow* window) : Means(window)
    {
        const auto* wayland = application();
        if (!wayland || !wayland->display() || !wayland->seat() || !wayland->keyboard())
            return;
        m_display = wayland->display();
        m_seat = wayland->seat();
        static constexpr wl_registry_listener listener{
            .global = [](void* data, wl_registry* registry, uint32_t name, const char* interface, uint32_t) {
                if (qstrcmp(interface, zwp_keyboard_shortcuts_inhibit_manager_v1_interface.name) == 0)
                    static_cast<WaylandMeans*>(data)->begin(registry, name);
            },
            .global_remove = [](void*, wl_registry*, uint32_t) {}};
        m_registry = wl_display_get_registry(m_display);
        wl_registry_add_listener(m_registry, &listener, this);
        wl_display_flush(m_display);
    }
    ~WaylandMeans() override
    {
        // After KWin has been replaced Qt has another connection, and what belonged to the old one has gone with it.
        const auto* wayland = application();
        if (!m_display || !wayland || wayland->display() != m_display)
            return;
        release();
        if (m_keyboard && wl_keyboard_get_version(m_keyboard) >= WL_KEYBOARD_RELEASE_SINCE_VERSION)
            wl_keyboard_release(m_keyboard);
        else if (m_keyboard)
            wl_keyboard_destroy(m_keyboard);
        if (m_manager)
            zwp_keyboard_shortcuts_inhibit_manager_v1_destroy(m_manager);
        wl_registry_destroy(m_registry);
        wl_display_flush(m_display);
    }

private:
    static QNativeInterface::QWaylandApplication* application() { return qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>(); }

    void begin(wl_registry* registry, uint32_t name)
    {
        m_manager = static_cast<zwp_keyboard_shortcuts_inhibit_manager_v1*>(
            wl_registry_bind(registry, name, &zwp_keyboard_shortcuts_inhibit_manager_v1_interface, 1));
        static constexpr wl_keyboard_listener listener{
            .keymap = [](void*, wl_keyboard*, uint32_t, int32_t file, uint32_t) { ::close(file); },
            .enter = [](void* data, wl_keyboard*, uint32_t, wl_surface* surface, wl_array*) { static_cast<WaylandMeans*>(data)->inhibit(surface); },
            .leave = [](void* data, wl_keyboard*, uint32_t, wl_surface*) { static_cast<WaylandMeans*>(data)->release(); },
            .key = [](void*, wl_keyboard*, uint32_t, uint32_t, uint32_t, uint32_t) {},
            .modifiers = [](void*, wl_keyboard*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {},
            .repeat_info = [](void*, wl_keyboard*, int32_t, int32_t) {}};
        m_keyboard = wl_seat_get_keyboard(m_seat);
        wl_keyboard_add_listener(m_keyboard, &listener, this);
        wl_display_flush(m_display);
    }
    void inhibit(wl_surface* surface)
    {
        if (!surface || m_inhibitor)
            return;
        m_inhibitor = zwp_keyboard_shortcuts_inhibit_manager_v1_inhibit_shortcuts(m_manager, surface, m_seat);
        static constexpr zwp_keyboard_shortcuts_inhibitor_v1_listener listener{
            .active = [](void*, zwp_keyboard_shortcuts_inhibitor_v1*) {}, .inactive = [](void*, zwp_keyboard_shortcuts_inhibitor_v1*) {}};
        zwp_keyboard_shortcuts_inhibitor_v1_add_listener(m_inhibitor, &listener, nullptr);
        wl_display_flush(m_display);
    }
    void release()
    {
        if (m_inhibitor)
            zwp_keyboard_shortcuts_inhibitor_v1_destroy(m_inhibitor);
        m_inhibitor = nullptr;
    }

    wl_display* m_display = nullptr;
    wl_seat* m_seat = nullptr;
    wl_registry* m_registry = nullptr;
    zwp_keyboard_shortcuts_inhibit_manager_v1* m_manager = nullptr;
    wl_keyboard* m_keyboard = nullptr;
    zwp_keyboard_shortcuts_inhibitor_v1* m_inhibitor = nullptr;
};

// GNOME has the same protocol, but asks the user. So only Clip's own hotkeys rest.
class ShortcutHold::GnomeMeans : public Means {
public:
    GnomeMeans(QWindow* window, std::function<void(bool)> rest) : Means(window), m_rest(std::move(rest)) { m_rest(true); }
    ~GnomeMeans() override { m_rest(false); }

private:
    const std::function<void(bool)> m_rest;
};

ShortcutHold::ShortcutHold(QWidget* widget, Hotkeys::Kind kind, std::function<void(bool)> rest)
{
    QWindow* window = widget->window()->windowHandle();
    if (!window || kind == Hotkeys::Kind::None || (kind == Hotkeys::Kind::Gnome && !rest))
        return;
    static std::weak_ptr<Means> current;
    m_means = current.lock();
    if (m_means && m_means->window == window)
        return;
    if (kind == Hotkeys::Kind::Gnome)
        m_means = std::make_shared<GnomeMeans>(window, std::move(rest));
    else if (QGuiApplication::platformName() == u"xcb")
        m_means = std::make_shared<X11Means>(window);
    else
        m_means = std::make_shared<WaylandMeans>(window);
    current = m_means;
}

ShortcutHold::~ShortcutHold() = default;

} // namespace clip::app
