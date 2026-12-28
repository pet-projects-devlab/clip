#include "x11_program.hpp"

#include <xcb/xcb.h>

#include <cstdlib>
#include <cstring>
#include <memory>

namespace clip::recorder {

namespace {

constexpr uint32_t maxNumbers = 1'024; // of a property, in units of 4 bytes
constexpr int32_t beforeCopyMs = 500; // a program may close its window while it copies
constexpr int32_t keptMs = 15'000;

// The times of the server start again after 49 days.
int32_t msBetween(uint32_t from, uint32_t to)
{
    return static_cast<int32_t>(to - from);
}

uint32_t atom(xcb_connection_t* x, QByteArrayView name)
{
    const std::unique_ptr<xcb_intern_atom_reply_t, decltype(&std::free)> reply(
        xcb_intern_atom_reply(x, xcb_intern_atom(x, 0, static_cast<uint16_t>(name.size()), name.data()), nullptr), &std::free);
    return reply ? reply->atom : uint32_t(XCB_ATOM_NONE);
}

QList<uint32_t> numbersIn(const QByteArray& data)
{
    QList<uint32_t> numbers(data.size() / 4);
    if (!numbers.isEmpty())
        std::memcpy(numbers.data(), data.constData(), static_cast<std::size_t>(numbers.size()) * 4);
    return numbers;
}

} // namespace

X11Programs::X11Programs(xcb_connection_t* x)
    : m_x(x), m_activeWindow(atom(x, "_NET_ACTIVE_WINDOW")), m_desktopFile(atom(x, "_KDE_NET_WM_DESKTOP_FILE")),
      m_gtkId(atom(x, "_GTK_APPLICATION_ID")), m_state(atom(x, "_NET_WM_STATE")), m_skipTaskbar(atom(x, "_NET_WM_STATE_SKIP_TASKBAR")),
      m_type(atom(x, "_NET_WM_WINDOW_TYPE")), m_desktopType(atom(x, "_NET_WM_WINDOW_TYPE_DESKTOP"))
{
    noteActive(0); // the time counts only for the one before
}

// Empty also if the window has gone: a reply without an error pointer swallows the error.
QByteArray X11Programs::property(uint32_t window, uint32_t name) const
{
    const std::unique_ptr<xcb_get_property_reply_t, decltype(&std::free)> reply(
        xcb_get_property_reply(m_x, xcb_get_property(m_x, 0, window, name, XCB_ATOM_ANY, 0, maxNumbers), nullptr), &std::free);
    if (!reply)
        return {};
    return {static_cast<const char*>(xcb_get_property_value(reply.get())), xcb_get_property_value_length(reply.get())};
}

WindowReport X11Programs::windowOf(uint32_t window) const
{
    QByteArray id = property(window, m_desktopFile);
    if (id.isEmpty())
        id = property(window, m_gtkId);
    return {.desktopFile = QString::fromUtf8(id),
            .windowClass = QString::fromUtf8(property(window, XCB_ATOM_WM_CLASS).split('\0').value(1)),
            .isHiddenFromTaskbar = numbersIn(property(window, m_state)).contains(m_skipTaskbar),
            .isDesktop = numbersIn(property(window, m_type)).contains(m_desktopType)};
}

uint32_t X11Programs::activeWindow() const
{
    return numbersIn(property(xcb_setup_roots_iterator(xcb_get_setup(m_x)).data->root, m_activeWindow)).value(0);
}

void X11Programs::noteActive(uint32_t time)
{
    const uint32_t active = activeWindow();
    if (!m_noted.isEmpty())
        m_noted.last().end = time;
    m_noted << Noted{.window = active == XCB_NONE ? WindowReport{.isWindow = false} : windowOf(active), .end = {}};
    forgetBefore(time);
}

void X11Programs::forgetBefore(uint32_t time)
{
    m_noted.removeIf([time](const Noted& noted) { return noted.end && msBetween(*noted.end, time) > keptMs; });
}

X11Programs::Windows X11Programs::look(uint32_t owner, std::optional<uint32_t> changedAt)
{
    const uint32_t active = activeWindow();
    Windows windows{.owner = windowOf(owner)};
    if (changedAt) {
        forgetBefore(*changedAt);
        for (const Noted& noted : std::as_const(m_noted)) {
            if (!noted.end || msBetween(*noted.end, *changedAt) <= beforeCopyMs)
                windows.before << noted.window;
        }
    }
    if (active == XCB_NONE)
        return windows;
    windows.active = windowOf(active);
    // The upper bits of a window's number tell to whom it belongs.
    windows.areOfOneProgram = ((active ^ owner) & ~xcb_get_setup(m_x)->resource_id_mask) == 0;
    return windows;
}

FoundProgram X11Programs::find(const Windows& windows)
{
    using Kind = ActivePrograms::Kind;
    FoundProgram found;
    const auto add = [&](const WindowReport& window) {
        const auto [kind, program] = m_kinds.of(window);
        if (kind != Kind::Program)
            return std::optional<Program>();
        if (!found.possible.contains(program.id))
            found.possible << program.id;
        return std::optional(program);
    };
    add(windows.owner);
    for (const WindowReport& window : windows.before)
        add(window);
    if (const std::optional<Program> active = add(windows.active); active && windows.areOfOneProgram)
        found.program = active;
    return found;
}

} // namespace clip::recorder
