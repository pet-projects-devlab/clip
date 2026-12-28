#include "plasma_windows.hpp"

#include "plasma-window-management-client.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QList>

#include <algorithm>
#include <functional>
#include <vector>

namespace clip::app {

namespace {

wl_display* connection()
{
    const auto* wayland = QGuiApplication::platformName() == u"wayland"
        ? qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>() : nullptr;
    return wayland ? wayland->display() : nullptr;
}

} // namespace

struct PlasmaWindows::Attempt {
    struct Window {
        Attempt* attempt;
        org_kde_plasma_window* handle;
        quint32 pid = 0;
        QByteArray appId{};
        bool isComplete = false;
        bool isAsked = false;
        bool isActive = false;
        bool isGone = false;
    };

    Attempt(wl_display* display, QByteArray appId, std::function<void()> done)
        : display(display), appId(std::move(appId)), done(std::move(done)), registry(wl_display_get_registry(display))
    {
        static constexpr wl_registry_listener listener{
            .global = [](void* data, wl_registry* registry, uint32_t name, const char* interface, uint32_t version) {
                auto* self = static_cast<Attempt*>(data);
                if (qstrcmp(interface, org_kde_plasma_window_management_interface.name) != 0 || version < 4)
                    return;
                self->version = std::min<uint32_t>(version, 16);
                self->management = static_cast<org_kde_plasma_window_management*>(
                    wl_registry_bind(registry, name, &org_kde_plasma_window_management_interface, self->version));
                org_kde_plasma_window_management_add_listener(self->management, &managementListener, self);
            },
            .global_remove = [](void*, wl_registry*, uint32_t) {}};
        wl_registry_add_listener(registry, &listener, this);
        wl_display_flush(display);
    }
    ~Attempt()
    {
        // After KWin has been replaced Qt has another connection, and what belonged to the old one has gone with it.
        if (display != connection())
            return;
        for (const auto& window : windows)
            org_kde_plasma_window_destroy(window->handle);
        if (management)
            org_kde_plasma_window_management_destroy(management);
        wl_registry_destroy(registry);
        wl_display_flush(display);
    }

    void add(org_kde_plasma_window* handle)
    {
        windows.push_back(std::make_unique<Window>(Window{this, handle}));
        org_kde_plasma_window_add_listener(handle, &windowListener, windows.back().get());
        wl_display_flush(display);
    }

    // The newest one of this program that has told all about itself. The small window has no name of a program.
    void look()
    {
        for (auto window = windows.rbegin(); window != windows.rend(); ++window) {
            Window& one = **window;
            if (!one.isComplete || one.isGone || one.pid != quint32(QCoreApplication::applicationPid()) || one.appId != appId)
                continue;
            if (one.isActive) {
                done();
            } else if (!one.isAsked) {
                one.isAsked = true;
                constexpr auto active = ORG_KDE_PLASMA_WINDOW_MANAGEMENT_STATE_ACTIVE;
                org_kde_plasma_window_set_state(one.handle, active, active);
                wl_display_flush(display);
            }
            return;
        }
    }

    static const org_kde_plasma_window_management_listener managementListener;
    static const org_kde_plasma_window_listener windowListener;

    wl_display* const display;
    const QByteArray appId;
    const std::function<void()> done; // may be called more than once
    wl_registry* const registry;
    org_kde_plasma_window_management* management = nullptr;
    quint32 version = 0;
    std::vector<std::unique_ptr<Window>> windows;
};

// Every event up to version 16 needs a function, also those that mean nothing here.
constexpr org_kde_plasma_window_management_listener PlasmaWindows::Attempt::managementListener{
    .show_desktop_changed = [](void*, org_kde_plasma_window_management*, uint32_t) {},
    .window = [](void* data, org_kde_plasma_window_management* management, uint32_t id) {
        auto* self = static_cast<Attempt*>(data);
        if (self->version < 13) // else the next one but two comes for the same window
            self->add(org_kde_plasma_window_management_get_window(management, id));
    },
    .stacking_order_changed = [](void*, org_kde_plasma_window_management*, wl_array*) {},
    .stacking_order_uuid_changed = [](void*, org_kde_plasma_window_management*, const char*) {},
    .window_with_uuid = [](void* data, org_kde_plasma_window_management* management, uint32_t, const char* uuid) {
        static_cast<Attempt*>(data)->add(org_kde_plasma_window_management_get_window_by_uuid(management, uuid));
    },
    .stacking_order_changed_2 = [](void*, org_kde_plasma_window_management*) {}};

constexpr org_kde_plasma_window_listener PlasmaWindows::Attempt::windowListener{
    .title_changed = [](void*, org_kde_plasma_window*, const char*) {},
    .app_id_changed = [](void* data, org_kde_plasma_window*, const char* id) {
        auto* window = static_cast<Window*>(data);
        window->appId = id;
        window->attempt->look();
    },
    .state_changed = [](void* data, org_kde_plasma_window*, uint32_t flags) {
        auto* window = static_cast<Window*>(data);
        window->isActive = flags & ORG_KDE_PLASMA_WINDOW_MANAGEMENT_STATE_ACTIVE;
        window->attempt->look();
    },
    .virtual_desktop_changed = [](void*, org_kde_plasma_window*, int32_t) {},
    .themed_icon_name_changed = [](void*, org_kde_plasma_window*, const char*) {},
    .unmapped = [](void* data, org_kde_plasma_window*) { static_cast<Window*>(data)->isGone = true; },
    .initial_state = [](void* data, org_kde_plasma_window*) {
        auto* window = static_cast<Window*>(data);
        window->isComplete = true;
        window->attempt->look();
    },
    .parent_window = [](void*, org_kde_plasma_window*, org_kde_plasma_window*) {},
    .geometry = [](void*, org_kde_plasma_window*, int32_t, int32_t, uint32_t, uint32_t) {},
    .icon_changed = [](void*, org_kde_plasma_window*) {},
    .pid_changed = [](void* data, org_kde_plasma_window*, uint32_t pid) { static_cast<Window*>(data)->pid = pid; },
    .virtual_desktop_entered = [](void*, org_kde_plasma_window*, const char*) {},
    .virtual_desktop_left = [](void*, org_kde_plasma_window*, const char*) {},
    .application_menu = [](void*, org_kde_plasma_window*, const char*, const char*) {},
    .activity_entered = [](void*, org_kde_plasma_window*, const char*) {},
    .activity_left = [](void*, org_kde_plasma_window*, const char*) {},
    .resource_name_changed = [](void*, org_kde_plasma_window*, const char*) {},
    .client_geometry = [](void*, org_kde_plasma_window*, int32_t, int32_t, uint32_t, uint32_t) {}};

PlasmaWindows::PlasmaWindows(QByteArray appId, QObject* parent) : QObject(parent), m_appId(std::move(appId))
{
    m_limit.setSingleShot(true);
    m_limit.setInterval(1'000);
    connect(&m_limit, &QTimer::timeout, this, &PlasmaWindows::end);
}

PlasmaWindows::~PlasmaWindows() = default;

void PlasmaWindows::activateOwn()
{
    m_attempt.reset();
    wl_display* display = connection();
    if (!display)
        return;
    // Not at once: it is called from a function that belongs to the attempt.
    m_attempt = std::make_unique<Attempt>(display, m_appId, [this] { m_limit.start(0); });
    m_limit.start(1'000);
}

void PlasmaWindows::end()
{
    m_attempt.reset();
}

} // namespace clip::app
