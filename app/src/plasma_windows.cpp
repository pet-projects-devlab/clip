#include "plasma_windows.hpp"

#include "fake-input-client.h"
#include "keystate-client.h"
#include "plasma-window-management-client.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QScreen>

#include <algorithm>
#include <array>
#include <vector>

#include <sys/stat.h>

namespace clip::app {

namespace {

wl_display* display()
{
    const auto* wayland = QGuiApplication::platformName() == u"wayland"
        ? qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>() : nullptr;
    return wayland ? wayland->display() : nullptr;
}

// Tells one connection from the next, which may lie at the same address in memory.
quint64 socketOf(wl_display* display)
{
    struct stat info {};
    return display && ::fstat(wl_display_get_fd(display), &info) == 0 ? info.st_ino : 0;
}

} // namespace

// After KWin has been replaced Qt has another connection, and nothing tells reliably whether what belongs to this one
// is still there. So a connection that is given up is neither used nor freed any more; it only has no owner.
struct PlasmaWindows::Connection {
    struct Known {
        Connection* connection;
        org_kde_plasma_window* handle;
        Window window;
        bool isComplete = false;
    };

    struct Question {
        Connection* connection;
        std::function<void()> then;
        wl_callback* callback;
    };

    PlasmaWindows* owner;
    wl_display* const wayland;
    const quint64 socket;
    wl_registry* const registry;
    org_kde_plasma_window_management* management = nullptr;
    org_kde_kwin_fake_input* input = nullptr;
    org_kde_kwin_keystate* keys = nullptr;
    quint32 version = 0;
    std::array<quint32, 8> keyStates{};
    bool isComplete = false; // everything that is offered has been told
    std::vector<std::unique_ptr<Known>> windows; // in the order in which they came
    std::vector<std::unique_ptr<Question>> questions; // that have no answer yet

    Connection(PlasmaWindows* owner, wl_display* wayland) : owner(owner), wayland(wayland), socket(socketOf(wayland)), registry(wl_display_get_registry(wayland))
    {
        static constexpr wl_registry_listener listener{
            .global = [](void* data, wl_registry* registry, uint32_t name, const char* interface, uint32_t offered) {
                static_cast<Connection*>(data)->bind(registry, name, interface, offered);
            },
            .global_remove = [](void*, wl_registry*, uint32_t) {}};
        wl_registry_add_listener(registry, &listener, this);
        // The first answer ends the list of interfaces, the second one that of the windows and keys.
        afterAnswer([this] {
            afterAnswer([this] {
                isComplete = true;
                tell();
            });
        });
    }

    void bind(wl_registry* registry, uint32_t name, const char* interface, uint32_t offered)
    {
        if (!owner)
            return;
        if (qstrcmp(interface, org_kde_plasma_window_management_interface.name) == 0 && offered >= 4) {
            version = std::min<uint32_t>(offered, 16);
            management = static_cast<org_kde_plasma_window_management*>(
                wl_registry_bind(registry, name, &org_kde_plasma_window_management_interface, version));
            org_kde_plasma_window_management_add_listener(management, &managementListener, this);
        } else if (qstrcmp(interface, org_kde_kwin_fake_input_interface.name) == 0 && offered >= 4) {
            input = static_cast<org_kde_kwin_fake_input*>(
                wl_registry_bind(registry, name, &org_kde_kwin_fake_input_interface, std::min<uint32_t>(offered, 5)));
            org_kde_kwin_fake_input_authenticate(input, "Clip", "paste the chosen entry");
        } else if (qstrcmp(interface, org_kde_kwin_keystate_interface.name) == 0 && offered >= 5) {
            keys = static_cast<org_kde_kwin_keystate*>(wl_registry_bind(registry, name, &org_kde_kwin_keystate_interface, 5));
            org_kde_kwin_keystate_add_listener(keys, &keyListener, this);
            org_kde_kwin_keystate_fetchStates(keys);
        }
    }

    // Only while the connection is certainly there.
    void close()
    {
        owner = nullptr;
        for (const auto& question : questions)
            wl_callback_destroy(question->callback);
        questions.clear();
        for (const auto& known : windows)
            org_kde_plasma_window_destroy(known->handle);
        windows.clear();
        if (management)
            org_kde_plasma_window_management_destroy(management);
        if (input && org_kde_kwin_fake_input_get_version(input) >= ORG_KDE_KWIN_FAKE_INPUT_DESTROY_SINCE_VERSION)
            org_kde_kwin_fake_input_destroy(input);
        else if (input) // KWin would end the connection at a request that it does not know
            wl_proxy_destroy(reinterpret_cast<wl_proxy*>(input));
        if (keys)
            org_kde_kwin_keystate_destroy(keys);
        wl_registry_destroy(registry);
        wl_display_flush(wayland);
    }

    void afterAnswer(std::function<void()> then)
    {
        static constexpr wl_callback_listener listener{[](void* data, wl_callback* callback, uint32_t) {
            Connection* const self = static_cast<Question*>(data)->connection;
            const auto then = std::move(static_cast<Question*>(data)->then);
            std::erase_if(self->questions, [data](const auto& one) { return one.get() == data; });
            wl_callback_destroy(callback);
            if (self->owner)
                then();
        }};
        questions.push_back(std::make_unique<Question>(Question{this, std::move(then), wl_display_sync(wayland)}));
        wl_callback_add_listener(questions.back()->callback, &listener, questions.back().get());
        wl_display_flush(wayland);
    }

    void add(org_kde_plasma_window* handle, const QByteArray& id)
    {
        windows.push_back(std::make_unique<Known>(Known{this, handle, {}}));
        windows.back()->window.id = id;
        org_kde_plasma_window_add_listener(handle, &windowListener, windows.back().get());
        wl_display_flush(wayland);
    }
    void tell() const
    {
        if (owner && isComplete)
            emit owner->changed();
    }

    static const org_kde_plasma_window_management_listener managementListener;
    static const org_kde_plasma_window_listener windowListener;
    static const org_kde_kwin_keystate_listener keyListener;
};

constexpr org_kde_kwin_keystate_listener PlasmaWindows::Connection::keyListener{
    .stateChanged = [](void* data, org_kde_kwin_keystate*, uint32_t key, uint32_t state) {
        auto* self = static_cast<Connection*>(data);
        if (key >= self->keyStates.size())
            return;
        self->keyStates[key] = state;
        self->tell();
    }};

// Every event up to version 16 needs a function, also those that mean nothing here.
constexpr org_kde_plasma_window_management_listener PlasmaWindows::Connection::managementListener{
    .show_desktop_changed = [](void*, org_kde_plasma_window_management*, uint32_t) {},
    .window = [](void* data, org_kde_plasma_window_management* management, uint32_t id) {
        auto* self = static_cast<Connection*>(data);
        if (self->owner && self->version < 13) // else the next one but two comes for the same window
            self->add(org_kde_plasma_window_management_get_window(management, id), QByteArray::number(id));
    },
    .stacking_order_changed = [](void*, org_kde_plasma_window_management*, wl_array*) {},
    .stacking_order_uuid_changed = [](void*, org_kde_plasma_window_management*, const char*) {},
    .window_with_uuid = [](void* data, org_kde_plasma_window_management* management, uint32_t, const char* uuid) {
        auto* self = static_cast<Connection*>(data);
        if (self->owner)
            self->add(org_kde_plasma_window_management_get_window_by_uuid(management, uuid), uuid);
    },
    .stacking_order_changed_2 = [](void*, org_kde_plasma_window_management*) {}};

constexpr org_kde_plasma_window_listener PlasmaWindows::Connection::windowListener{
    .title_changed = [](void*, org_kde_plasma_window*, const char*) {},
    .app_id_changed = [](void* data, org_kde_plasma_window*, const char* id) {
        auto* known = static_cast<Known*>(data);
        known->window.appId = QString::fromUtf8(id);
        known->connection->tell();
    },
    .state_changed = [](void* data, org_kde_plasma_window*, uint32_t flags) {
        auto* known = static_cast<Known*>(data);
        known->window.isActive = flags & ORG_KDE_PLASMA_WINDOW_MANAGEMENT_STATE_ACTIVE;
        known->window.isMinimised = flags & ORG_KDE_PLASMA_WINDOW_MANAGEMENT_STATE_MINIMIZED;
        known->window.isSkippedByTaskbar = flags & ORG_KDE_PLASMA_WINDOW_MANAGEMENT_STATE_SKIPTASKBAR;
        known->connection->tell();
    },
    .virtual_desktop_changed = [](void*, org_kde_plasma_window*, int32_t) {},
    .themed_icon_name_changed = [](void*, org_kde_plasma_window*, const char*) {},
    .unmapped = [](void* data, org_kde_plasma_window* handle) {
        Connection* connection = static_cast<Known*>(data)->connection;
        if (!connection->owner)
            return;
        std::erase_if(connection->windows, [data](const auto& one) { return one.get() == data; });
        org_kde_plasma_window_destroy(handle);
        connection->tell();
    },
    .initial_state = [](void* data, org_kde_plasma_window*) {
        auto* known = static_cast<Known*>(data);
        known->isComplete = true;
        known->connection->tell();
    },
    .parent_window = [](void*, org_kde_plasma_window*, org_kde_plasma_window*) {},
    .geometry = [](void*, org_kde_plasma_window*, int32_t, int32_t, uint32_t, uint32_t) {},
    .icon_changed = [](void*, org_kde_plasma_window*) {},
    .pid_changed = [](void* data, org_kde_plasma_window*, uint32_t pid) { static_cast<Known*>(data)->window.pid = pid; },
    .virtual_desktop_entered = [](void*, org_kde_plasma_window*, const char*) {},
    .virtual_desktop_left = [](void*, org_kde_plasma_window*, const char*) {},
    .application_menu = [](void*, org_kde_plasma_window*, const char*, const char*) {},
    .activity_entered = [](void*, org_kde_plasma_window*, const char*) {},
    .activity_left = [](void*, org_kde_plasma_window*, const char*) {},
    .resource_name_changed = [](void*, org_kde_plasma_window*, const char*) {},
    .client_geometry = [](void*, org_kde_plasma_window*, int32_t, int32_t, uint32_t, uint32_t) {}};

PlasmaWindows::PlasmaWindows(QString appId, QObject* parent) : QObject(parent), m_appId(std::move(appId))
{
    m_ownLimit.setSingleShot(true);
    m_ownLimit.setInterval(1'000);
    connect(this, &PlasmaWindows::changed, this, &PlasmaWindows::lookForOwn);
    // With a new connection to KWin all screens are new, too.
    connect(qGuiApp, &QGuiApplication::screenAdded, this, &PlasmaWindows::connectAnew, Qt::QueuedConnection);
    connectAnew();
}

PlasmaWindows::~PlasmaWindows()
{
    if (Connection* connection = current())
        connection->close();
    else if (m_connection)
        m_connection->owner = nullptr;
}

// For a moment after KWin has gone Qt has another connection already.
PlasmaWindows::Connection* PlasmaWindows::current() const
{
    wl_display* const wayland = display();
    return m_connection && m_connection->wayland == wayland && m_connection->socket == socketOf(wayland) ? m_connection : nullptr;
}

void PlasmaWindows::connectAnew()
{
    if (current())
        return; // only another screen, and a key may be down
    // Reachable for ever, see Connection.
    static std::vector<std::unique_ptr<Connection>> all;
    if (m_connection)
        m_connection->owner = nullptr;
    m_connection = nullptr;
    if (wl_display* wayland = display())
        m_connection = all.emplace_back(std::make_unique<Connection>(this, wayland)).get();
    emit changed();
}

PlasmaWindows::Access PlasmaWindows::access() const
{
    if (!m_connection)
        return Access::None;
    if (!current() || !m_connection->isComplete)
        return Access::Pending;
    if (m_connection->management && m_connection->input && m_connection->keys)
        return Access::Ready;
    return qgetenv("XDG_CURRENT_DESKTOP").split(':').contains("KDE") ? Access::Refused : Access::None;
}

std::optional<PlasmaWindows::Window> PlasmaWindows::active() const
{
    if (m_connection) {
        for (const auto& known : m_connection->windows) {
            if (known->isComplete && known->window.isActive)
                return known->window;
        }
    }
    return std::nullopt;
}

std::optional<PlasmaWindows::Window> PlasmaWindows::find(const QByteArray& id) const
{
    if (m_connection) {
        for (const auto& known : m_connection->windows) {
            if (known->isComplete && known->window.id == id)
                return known->window;
        }
    }
    return std::nullopt;
}

void PlasmaWindows::activate(const QByteArray& id)
{
    if (!current())
        return;
    for (const auto& known : m_connection->windows) {
        if (known->window.id != id)
            continue;
        constexpr auto active = ORG_KDE_PLASMA_WINDOW_MANAGEMENT_STATE_ACTIVE;
        org_kde_plasma_window_set_state(known->handle, active, active);
        wl_display_flush(m_connection->wayland);
        return;
    }
}

void PlasmaWindows::activateOwn()
{
    m_ownAsked.clear();
    m_ownLimit.start();
    lookForOwn();
}

// The small window has no name of a program.
void PlasmaWindows::lookForOwn()
{
    if (!m_ownLimit.isActive() || !m_connection)
        return;
    const auto& windows = m_connection->windows;
    const auto own = std::find_if(windows.rbegin(), windows.rend(), [this](const auto& known) {
        return known->isComplete && known->window.pid == QCoreApplication::applicationPid() && known->window.appId == m_appId;
    });
    if (own == windows.rend())
        return;
    const Window& window = (*own)->window;
    if (window.isActive) {
        m_ownLimit.stop();
    } else if (window.id != m_ownAsked) {
        m_ownAsked = window.id;
        activate(window.id);
    }
}

void PlasmaWindows::askModifiers(std::function<void(const QSet<Modifier>&)> answer)
{
    if (!current() || !m_connection->keys)
        return;
    org_kde_kwin_keystate_fetchStates(m_connection->keys);
    m_connection->afterAnswer([connection = m_connection, answer = std::move(answer)] {
        QSet<Modifier> down;
        for (const Modifier key : {Modifier::Alt, Modifier::Ctrl, Modifier::Shift, Modifier::Meta, Modifier::AltGr}) {
            if (connection->keyStates[static_cast<std::size_t>(key)] == ORG_KDE_KWIN_KEYSTATE_STATE_PRESSED) // not only locked
                down << key;
        }
        answer(down);
    });
}

void PlasmaWindows::setKey(quint32 code, bool isDown)
{
    if (!current() || !m_connection->input)
        return;
    org_kde_kwin_fake_input_keyboard_key(m_connection->input, code, isDown);
    wl_display_flush(m_connection->wayland);
}

} // namespace clip::app
