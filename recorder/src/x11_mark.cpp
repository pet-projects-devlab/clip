#include "x11_mark.hpp"
#include "format_names.hpp"

#include <xcb/xcb.h>
#include <xcb/xfixes.h>

#include <poll.h>

#include <algorithm>
#include <cstdlib>
#include <span>
#include <utility>

namespace clip::recorder {

namespace {

// KWin offers a copy of an X11 program on Wayland at once. Longer, in case two of them come together.
constexpr qint64 sameCopyMs = 1'000;
constexpr int answerMs = 1'000;
constexpr uint32_t maxTargets = 10'000;

template <class Reply> std::unique_ptr<Reply, decltype(&std::free)> owned(Reply* reply)
{
    return {reply, &std::free};
}

uint32_t atom(xcb_connection_t* x, QByteArrayView name)
{
    const auto reply = owned(xcb_intern_atom_reply(x, xcb_intern_atom(x, 0, static_cast<uint16_t>(name.size()), name.data()), nullptr));
    return reply ? reply->atom : uint32_t(XCB_ATOM_NONE);
}

} // namespace

X11Mark::X11Mark() : m_x(nullptr, &xcb_disconnect)
{
    connect();
}

X11Mark::~X11Mark() = default;

void X11Mark::connect()
{
    if (qEnvironmentVariableIsEmpty("DISPLAY"))
        return; // a session without X11 programs
    m_x.reset(xcb_connect(nullptr, nullptr));
    m_state = State::None;
    m_isNew = false;
    xcb_connection_t* x = m_x.get();
    const auto* xfixes = xcb_connection_has_error(x) ? nullptr : xcb_get_extension_data(x, &xcb_xfixes_id);
    if (!xfixes || !xfixes->present) {
        m_x.reset();
        return;
    }
    m_ownerEvent = xfixes->first_event;
    owned(xcb_xfixes_query_version_reply(x, xcb_xfixes_query_version(x, 1, 0), nullptr));
    m_clipboard = atom(x, "CLIPBOARD");
    m_targets = atom(x, "TARGETS");
    m_mark = atom(x, passwordMark);
    m_property = atom(x, "CLIP_PASSWORD_MARK");
    m_managerCheck = atom(x, "_NET_SUPPORTING_WM_CHECK");
    m_window = xcb_generate_id(x);
    xcb_create_window(x, XCB_COPY_FROM_PARENT, m_window, xcb_setup_roots_iterator(xcb_get_setup(x)).data->root, 0, 0, 1, 1, 0,
                      XCB_WINDOW_CLASS_INPUT_ONLY, XCB_COPY_FROM_PARENT, 0, nullptr);
    xcb_xfixes_select_selection_input(x, m_window, m_clipboard, XCB_XFIXES_SELECTION_EVENT_MASK_SET_SELECTION_OWNER);
    // Who copied before cannot be known, so the present content counts as the X11 program's.
    const auto owner = owned(xcb_get_selection_owner_reply(x, xcb_get_selection_owner(x, m_clipboard), nullptr));
    m_isNew = owner && owner->owner != XCB_NONE && !isCompositor(owner->owner);
    m_sinceCopy.invalidate();
}

// KWin repeats every copy of a Wayland program for the X11 programs, a moment later and in its own name. As the window
// manager it names one of its windows on the root window; all windows of a program have the same first bits.
bool X11Mark::isCompositor(uint32_t owner)
{
    xcb_connection_t* x = m_x.get();
    const xcb_setup_t* setup = xcb_get_setup(x);
    const uint32_t root = xcb_setup_roots_iterator(setup).data->root;
    const auto reply = owned(xcb_get_property_reply(x, xcb_get_property(x, 0, root, m_managerCheck, XCB_ATOM_WINDOW, 0, 1), nullptr));
    if (!reply || reply->format != 32 || reply->value_len != 1)
        return false;
    const uint32_t manager = *static_cast<const uint32_t*>(xcb_get_property_value(reply.get()));
    return ((owner ^ manager) & ~setup->resource_id_mask) == 0;
}

void X11Mark::take(const void* event)
{
    const int type = *static_cast<const uint8_t*>(event) & 0x7f;
    if (type == m_ownerEvent) {
        const auto& change = *static_cast<const xcb_xfixes_selection_notify_event_t*>(event);
        if (change.owner != XCB_NONE && isCompositor(change.owner)) {
            ++m_repeats; // no copy of an X11 program
            return;
        }
        m_isNew = change.owner != XCB_NONE;
        m_state = State::None;
        m_copies += m_isNew ? 1 : 0;
        if (m_isNew)
            m_sinceCopy.start();
        else
            m_sinceCopy.invalidate();
    } else if (type == XCB_SELECTION_NOTIFY) {
        const auto& answer = *static_cast<const xcb_selection_notify_event_t*>(event);
        if (answer.target != m_requested)
            return; // too late
        m_hasAnswer = true;
        m_answer = answer.property;
    }
}

void X11Mark::takeEvents()
{
    while (const auto event = owned(xcb_poll_for_event(m_x.get())))
        take(event.get());
}

bool X11Mark::request(uint32_t target, QDeadlineTimer deadline)
{
    m_requested = target;
    m_hasAnswer = false;
    xcb_delete_property(m_x.get(), m_window, m_property);
    xcb_convert_selection(m_x.get(), m_window, m_clipboard, target, m_property, XCB_CURRENT_TIME);
    xcb_flush(m_x.get());
    while (true) {
        takeEvents();
        if (m_hasAnswer)
            return true;
        if (deadline.hasExpired() || xcb_connection_has_error(m_x.get()))
            return false;
        pollfd wait{xcb_get_file_descriptor(m_x.get()), POLLIN, 0};
        ::poll(&wait, 1, static_cast<int>(std::clamp<qint64>(deadline.remainingTime(), 1, answerMs)));
    }
}

X11Mark::State X11Mark::ask()
{
    if (!request(m_targets, QDeadlineTimer(answerMs)))
        return xcb_connection_has_error(m_x.get()) ? State::None : State::NoAnswer;
    if (m_answer == XCB_NONE)
        return State::None;
    const auto reply = owned(xcb_get_property_reply(
        m_x.get(), xcb_get_property(m_x.get(), 1, m_window, m_property, XCB_ATOM_ATOM, 0, maxTargets), nullptr));
    if (!reply || reply->format != 32)
        return State::None;
    const std::span names(static_cast<const uint32_t*>(xcb_get_property_value(reply.get())), reply->value_len);
    return std::ranges::find(names, m_mark) != names.end() ? State::Offered : State::None;
}

bool X11Mark::hasNewCopy()
{
    if (!m_x || xcb_connection_has_error(m_x.get())) { // KWin starts the X11 display again after a crash
        connect();
        return m_isNew;
    }
    takeEvents();
    return m_sinceCopy.isValid() && m_sinceCopy.elapsed() <= sameCopyMs;
}

quint64 X11Mark::copies()
{
    if (m_x)
        takeEvents();
    return m_copies;
}

quint64 X11Mark::repeats()
{
    if (m_x)
        takeEvents();
    return m_repeats;
}

X11Mark::State X11Mark::state()
{
    if (!m_x)
        return State::None;
    takeEvents();
    while (std::exchange(m_isNew, false)) { // again if another program copies meanwhile
        const State state = ask();
        if (!m_isNew)
            m_state = state;
    }
    return m_state;
}

Content X11Mark::read(qint64 maxBytes, QDeadlineTimer deadline)
{
    if (!m_x || !request(m_mark, std::min(deadline, QDeadlineTimer(answerMs))) || m_answer == XCB_NONE)
        return {Outcome::NoAnswer, {}};
    const auto reply = owned(xcb_get_property_reply(
        m_x.get(), xcb_get_property(m_x.get(), 1, m_window, m_property, XCB_ATOM_ANY, 0, static_cast<uint32_t>(maxBytes / 4)), nullptr));
    if (!reply || reply->format != 8)
        return {Outcome::NoAnswer, {}};
    return {Outcome::Complete,
            QByteArray(static_cast<const char*>(xcb_get_property_value(reply.get())), xcb_get_property_value_length(reply.get()))};
}

} // namespace clip::recorder
