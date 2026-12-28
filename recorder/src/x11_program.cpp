#include "x11_program.hpp"
#include "process.hpp"

#include <xcb/res.h>
#include <xcb/xcb.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>

namespace clip::recorder {

namespace {

constexpr uint32_t maxNumbers = 1'024; // of a property, in units of 4 bytes
constexpr int32_t beforeCopyMs = 500; // a program may close its window while it copies
constexpr int32_t keptMs = 15'000;
constexpr qsizetype maxTitles = 1'000;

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

qint64 processOf(xcb_connection_t* x, uint32_t window)
{
    const xcb_res_client_id_spec_t wanted{window, XCB_RES_CLIENT_ID_MASK_LOCAL_CLIENT_PID};
    const std::unique_ptr<xcb_res_query_client_ids_reply_t, decltype(&std::free)> reply(
        xcb_res_query_client_ids_reply(x, xcb_res_query_client_ids(x, 1, &wanted), nullptr), &std::free);
    if (!reply)
        return 0;
    for (auto one = xcb_res_query_client_ids_ids_iterator(reply.get()); one.rem > 0; xcb_res_client_id_value_next(&one)) {
        if (xcb_res_client_id_value_value_length(one.data) > 0)
            return *xcb_res_client_id_value_value(one.data);
    }
    return 0;
}

X11Programs::X11Programs(xcb_connection_t* x)
    : m_x(x), m_activeWindow(atom(x, "_NET_ACTIVE_WINDOW")), m_title(atom(x, "_NET_WM_NAME")), m_desktopFile(atom(x, "_KDE_NET_WM_DESKTOP_FILE")),
      m_gtkId(atom(x, "_GTK_APPLICATION_ID")), m_state(atom(x, "_NET_WM_STATE")), m_skipTaskbar(atom(x, "_NET_WM_STATE_SKIP_TASKBAR")),
      m_type(atom(x, "_NET_WM_WINDOW_TYPE")), m_desktopType(atom(x, "_NET_WM_WINDOW_TYPE_DESKTOP"))
{
    noteActive(0); // the time counts only for the one before
}

X11Programs::~X11Programs()
{
    if (m_thread.joinable()) {
        ::eventfd_write(m_stop, 1);
        m_thread.join();
    }
    if (m_stop >= 0)
        ::close(m_stop);
}

void X11Programs::watch()
{
    xcb_connection_t* const x = xcb_connect(nullptr, nullptr);
    m_stop = ::eventfd(0, EFD_CLOEXEC);
    if (xcb_connection_has_error(x) != 0 || m_stop < 0) {
        forgetAll();
        xcb_disconnect(x);
        return;
    }
    const uint32_t root = xcb_setup_roots_iterator(xcb_get_setup(x)).data->root;
    const uint32_t events = XCB_EVENT_MASK_PROPERTY_CHANGE;
    xcb_change_window_attributes(x, root, XCB_CW_EVENT_MASK, &events);
    // Not every window manager says that the active window has closed. The server does, but without the time; that comes
    // with the change of a property of this window.
    const uint32_t clock = xcb_generate_id(x);
    xcb_create_window(x, XCB_COPY_FROM_PARENT, clock, root, 0, 0, 1, 1, 0, XCB_WINDOW_CLASS_INPUT_ONLY, XCB_COPY_FROM_PARENT,
                      XCB_CW_EVENT_MASK, &events);
    std::free(xcb_get_input_focus_reply(x, xcb_get_input_focus(x), nullptr)); // from now on every change is told
    const auto note = [this, x](uint32_t time) {
        if (const uint32_t active = noteActive(time); active != XCB_NONE) {
            const uint32_t closing = XCB_EVENT_MASK_STRUCTURE_NOTIFY;
            xcb_change_window_attributes(x, active, XCB_CW_EVENT_MASK, &closing); // an error if it has closed already
            xcb_flush(x);
        }
    };
    note(0);
    m_thread = std::thread([this, x, clock, note] {
        const auto askTime = [&] {
            xcb_change_property(x, XCB_PROP_MODE_APPEND, clock, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8, 0, nullptr);
            xcb_flush(x);
        };
        pollfd waits[] = {{xcb_get_file_descriptor(x), POLLIN, 0}, {m_stop, POLLIN, 0}};
        while (true) {
            while (const std::unique_ptr<xcb_generic_event_t, decltype(&std::free)> event{xcb_poll_for_event(x), &std::free}) {
                const int type = event->response_type & 0x7f;
                const auto* change = reinterpret_cast<const xcb_property_notify_event_t*>(event.get());
                if (type == XCB_PROPERTY_NOTIFY && change->window == clock)
                    noteActive(change->time);
                else if (type == XCB_PROPERTY_NOTIFY && change->atom == m_activeWindow)
                    note(change->time);
                else if (type == XCB_DESTROY_NOTIFY || type == 0)
                    askTime();
            }
            if (xcb_connection_has_error(x) != 0 || (::poll(waits, 2, -1) < 0 && errno != EINTR) || waits[1].revents != 0)
                break;
        }
        if (waits[1].revents == 0)
            forgetAll();
        xcb_disconnect(x);
    });
}

// Nobody would say any more when the last window ends. The windows of the moment of a copy still count.
void X11Programs::forgetAll()
{
    std::fputs("clip-recorder: the active windows cannot be followed\n", stderr);
    const std::scoped_lock lock(m_mutex);
    m_noted.clear();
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

WindowReport X11Programs::windowOf(uint32_t window)
{
    QByteArray id = property(window, m_desktopFile);
    if (id.isEmpty())
        id = property(window, m_gtkId);
    WindowReport report{.desktopFile = QString::fromUtf8(id),
                        .windowClass = QString::fromUtf8(property(window, XCB_ATOM_WM_CLASS).split('\0').value(1)),
                        .isHiddenFromTaskbar = numbersIn(property(window, m_state)).contains(m_skipTaskbar),
                        .isDesktop = numbersIn(property(window, m_type)).contains(m_desktopType),
                        .process = runningProgram(processOf(m_x, window))};
    if (report.windowClass.isEmpty())
        return report;
    const auto isClass = [&](uint32_t title) {
        return QString::fromUtf8(property(window, title)).compare(report.windowClass, Qt::CaseInsensitive) == 0;
    };
    const bool isTitle = isClass(m_title) || isClass(XCB_ATOM_WM_NAME);
    const std::scoped_lock lock(m_mutex);
    if (isTitle) { // remembered, because titles change
        if (m_titles.size() >= maxTitles)
            m_titles.clear();
        m_titles.insert(window, report.windowClass);
    }
    report.isNamedAfterTitle = m_titles.value(window) == report.windowClass;
    return report;
}

uint32_t X11Programs::activeWindow() const
{
    return numbersIn(property(xcb_setup_roots_iterator(xcb_get_setup(m_x)).data->root, m_activeWindow)).value(0);
}

uint32_t X11Programs::noteActive(uint32_t time)
{
    const uint32_t active = activeWindow();
    const WindowReport window = active == XCB_NONE ? WindowReport{.isWindow = false} : windowOf(active);
    if (handover::timeFor("windows", 0) != 0) // for checks in real sessions
        std::fprintf(stderr, "clip-recorder: window: %s, %s\n", qUtf8Printable(window.desktopFile), qUtf8Printable(namesOf(window).join(u' ')));
    const std::scoped_lock lock(m_mutex);
    if (time == 0)
        m_noted.clear(); // when the one before ended is not known, and a wrong time could count for weeks
    else if (!m_noted.isEmpty())
        m_noted.last().end = time;
    m_noted << Noted{.window = window, .end = {}};
    forgetBefore(time);
    return active;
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
        const std::scoped_lock lock(m_mutex);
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
        if (kind != Kind::Program && kind != Kind::Nameless)
            return std::optional<Program>();
        for (const QString& name : QStringList{program.id} + namesOf(window)) {
            if (!name.isEmpty() && !found.possible.contains(name, Qt::CaseInsensitive))
                found.possible << name;
        }
        return kind == Kind::Program ? std::optional(program) : std::nullopt;
    };
    add(windows.owner);
    for (const WindowReport& window : windows.before)
        add(window);
    if (const std::optional<Program> active = add(windows.active); active && windows.areOfOneProgram)
        found.program = active;
    return found;
}

} // namespace clip::recorder
