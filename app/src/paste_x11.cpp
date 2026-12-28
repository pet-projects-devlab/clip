#include "paste_x11.hpp"
#include "handover.hpp"
#include "reader_lookup.hpp"

#include <KX11Extras>

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>

#include <xcb/res.h>
#include <xcb/xcb.h>
#include <xcb/xtest.h>

#include <linux/input-event-codes.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <memory>

namespace clip::app {

namespace {

constexpr int focusTries = 10, focusTryMs = 10;
constexpr quint8 offset = 8; // from the numbers of evdev to those of X11
constexpr std::array<quint8, 3> locks{KEY_CAPSLOCK + offset, KEY_NUMLOCK + offset, KEY_SCROLLLOCK + offset};

const QString lockService = QStringLiteral("org.freedesktop.ScreenSaver");
const QString lockPath = QStringLiteral("/org/freedesktop/ScreenSaver");

template <class T>
std::unique_ptr<T, decltype(&std::free)> owned(T* reply)
{
    return {reply, &std::free};
}

quint8 codeOnX11(PasteKey key) { return static_cast<quint8>(codeOf(key) + offset); }

quint32 atom(xcb_connection_t* x, QByteArrayView name)
{
    const auto reply = owned(xcb_intern_atom_reply(x, xcb_intern_atom(x, 0, static_cast<uint16_t>(name.size()), name.data()), nullptr));
    return reply ? reply->atom : quint32(XCB_ATOM_NONE);
}

// Empty also if the window has gone: a reply without an error pointer swallows the error.
QByteArray propertyOf(xcb_connection_t* x, quint32 window, quint32 name)
{
    const auto reply = owned(xcb_get_property_reply(x, xcb_get_property(x, 0, window, name, XCB_ATOM_ANY, 0, 1'024), nullptr));
    if (!reply)
        return {};
    return {static_cast<const char*>(xcb_get_property_value(reply.get())), xcb_get_property_value_length(reply.get())};
}

QList<quint32> numbers(xcb_connection_t* x, quint32 window, quint32 name)
{
    const QByteArray data = propertyOf(x, window, name);
    QList<quint32> result(data.size() / 4);
    if (!result.isEmpty())
        std::memcpy(result.data(), data.constData(), static_cast<std::size_t>(result.size()) * 4);
    return result;
}

// As the X server knows it, 0 for a program on another computer.
qint64 processOf(xcb_connection_t* x, quint32 window)
{
    const xcb_res_client_id_spec_t wanted{window, XCB_RES_CLIENT_ID_MASK_LOCAL_CLIENT_PID};
    if (const auto reply = owned(xcb_res_query_client_ids_reply(x, xcb_res_query_client_ids(x, 1, &wanted), nullptr))) {
        for (auto one = xcb_res_query_client_ids_ids_iterator(reply.get()); one.rem > 0; xcb_res_client_id_value_next(&one)) {
            if (xcb_res_client_id_value_value_length(one.data) > 0)
                return *xcb_res_client_id_value_value(one.data);
        }
    }
    return 0;
}

// The upper bits of a window's number tell to whom it belongs.
bool areOfOneClient(xcb_connection_t* x, quint32 one, quint32 other)
{
    return ((one ^ other) & ~xcb_get_setup(x)->resource_id_mask) == 0;
}

QString notePath() { return QFileInfo(handover::socketPath()).path() + QStringLiteral("/keys-down"); }

} // namespace

PasteX11::PasteX11(PasteKWin::Entries entries)
    : m_entries(std::move(entries)), m_x(qGuiApp->nativeInterface<QNativeInterface::QX11Application>()->connection()),
      m_root(xcb_setup_roots_iterator(xcb_get_setup(m_x)).data->root), m_activeWindow(atom(m_x, "_NET_ACTIVE_WINDOW")),
      m_clipboard(atom(m_x, "CLIPBOARD"))
{
    // A window that has been closed or minimised. A closed one may only be hidden, and its number may be used again.
    connect(KX11Extras::self(), &KX11Extras::windowRemoved, this, [this](WId window) {
        if (window == m_lastUsed)
            m_lastUsed = XCB_NONE;
        m_unjudged.removeAll(static_cast<quint32>(window));
        emit changed();
    });
    connect(KX11Extras::self(), &KX11Extras::windowChanged, this, [this](WId window, NET::Properties properties) {
        if (window == m_lastUsed && properties.testFlag(NET::WMState))
            emit changed();
    });
    qGuiApp->installNativeEventFilter(this);

    QDBusConnection bus = QDBusConnection::sessionBus();
    bus.connect(lockService, lockPath, lockService, QStringLiteral("ActiveChanged"), this, SLOT(lockChanged(bool)));
    QDBusMessage call = QDBusMessage::createMethodCall(lockService, lockPath, lockService, QStringLiteral("GetActive"));
    call.setAutoStartService(false);
    auto* watcher = new QDBusPendingCallWatcher(bus.asyncCall(call), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher] {
        watcher->deleteLater();
        if (const QDBusPendingReply<bool> reply = *watcher; !reply.isError())
            m_isLocked = reply.value();
    });
    noteLastUsed();
}

PasteX11::~PasteX11() { cancel(); }

PasteDesktop::Access PasteX11::access() const { return m_entries() ? Access::Ready : Access::Pending; }

std::optional<Target> PasteX11::targetOf(quint32 window) const
{
    if (window == XCB_NONE || !m_entries())
        return std::nullopt;
    QByteArray program = propertyOf(m_x, window, atom(m_x, "_KDE_NET_WM_DESKTOP_FILE"));
    if (program.isEmpty())
        program = propertyOf(m_x, window, atom(m_x, "_GTK_APPLICATION_ID"));
    const QString windowClass = QString::fromUtf8(propertyOf(m_x, window, XCB_ATOM_WM_CLASS).split('\0').value(1));
    const bool isSkipped = numbers(m_x, window, atom(m_x, "_NET_WM_STATE")).contains(atom(m_x, "_NET_WM_STATE_SKIP_TASKBAR"));
    qint64 pid = processOf(m_x, window);
    if (pid == 0)
        pid = numbers(m_x, window, atom(m_x, "_NET_WM_PID")).value(0);
    if (pid == QCoreApplication::applicationPid())
        return std::nullopt;
    const PasteRule rule = ruleFor(QString::fromUtf8(program), windowClass, isSkipped, *m_entries());
    if (rule.kind == PasteRule::Kind::Refused)
        return std::nullopt;
    return Target{QByteArray::number(window), QString::fromUtf8(program.isEmpty() ? windowClass.toUtf8() : program), windowClass, rule.name, pid,
                  rule.keys, rule.canPaste()};
}

std::optional<Target> PasteX11::active() const { return targetOf(numbers(m_x, m_root, m_activeWindow).value(0)); }

// The keyboard goes to another window a moment before the window manager names that window as the active one.
void PasteX11::askActive(std::function<void(std::optional<Target>)> answer) { askActive(focusTries, answer); }

void PasteX11::askActive(int triesLeft, const std::function<void(std::optional<Target>)>& answer)
{
    const auto focus = owned(xcb_get_input_focus_reply(m_x, xcb_get_input_focus(m_x), nullptr));
    const quint32 window = numbers(m_x, m_root, m_activeWindow).value(0);
    // The window manager names the active window a little later than the focus moves, and in between it can name none.
    const auto hasFocus = [&](quint32 client) { return focus && areOfOneClient(m_x, focus->focus, client); };
    const QList<quint32> clients = numbers(m_x, m_root, atom(m_x, "_NET_CLIENT_LIST"));
    if (window == XCB_NONE ? std::ranges::none_of(clients, hasFocus) : hasFocus(window))
        answer(targetOf(window));
    else if (triesLeft == 0)
        answer(std::nullopt); // in doubt nothing is pasted
    else
        QTimer::singleShot(focusTryMs, this, [this, triesLeft, answer] { askActive(triesLeft - 1, answer); });
}

void PasteX11::noteLastUsed()
{
    const quint32 window = numbers(m_x, m_root, m_activeWindow).value(0);
    if (window == XCB_NONE)
        return;
    if (!m_entries()) {
        if (m_unjudged.isEmpty() || m_unjudged.last() != window)
            m_unjudged << window;
    } else if (targetOf(window)) {
        m_lastUsed = window;
    }
}

void PasteX11::programsKnown()
{
    for (const quint32 window : std::exchange(m_unjudged, {})) {
        if (targetOf(window))
            m_lastUsed = window;
    }
    emit changed();
}

std::optional<Target> PasteX11::lastUsed() const
{
    if (m_lastUsed == XCB_NONE || !numbers(m_x, m_root, atom(m_x, "_NET_CLIENT_LIST")).contains(m_lastUsed)
        || numbers(m_x, m_lastUsed, atom(m_x, "_NET_WM_STATE")).contains(atom(m_x, "_NET_WM_STATE_HIDDEN")))
        return std::nullopt;
    return targetOf(m_lastUsed);
}

void PasteX11::activate(const Target& target) { KX11Extras::forceActiveWindow(target.window.toUInt()); }

void PasteX11::askReleased(std::function<void(bool)> answer)
{
    check({}, {}, [this, answer = std::move(answer)](const Check& check) {
        // What the X server had sent before is handled by Qt first.
        QTimer::singleShot(0, this, [answer, isReleased = !check.isUserKeyDown] { answer(isReleased); });
    });
}

void PasteX11::askTaken(PasteKeys keys, std::function<void(bool)> answer) { askGlobalShortcut(keys, this, std::move(answer)); }

void PasteX11::check(const Target& target, const QSet<PasteKey>& own, std::function<void(Check)> answer)
{
    const quint32 window = target.window.toUInt();
    const auto focusAsked = xcb_get_input_focus(m_x);
    const auto keysAsked = xcb_query_keymap(m_x);
    const auto focus = owned(xcb_get_input_focus_reply(m_x, focusAsked, nullptr));
    const auto keys = owned(xcb_query_keymap_reply(m_x, keysAsked, nullptr));
    Check result;
    result.isTargetActive = window != XCB_NONE && !m_isLocked && focus && areOfOneClient(m_x, focus->focus, window)
        && numbers(m_x, m_root, m_activeWindow).value(0) == window;
    result.ownsClipboard = ownsClipboard();
    if (keys) {
        std::array<quint8, 32> down{};
        std::memcpy(down.data(), keys->keys, down.size());
        const auto ignore = [&](quint8 code) { down[code / 8] &= static_cast<quint8>(~(1U << (code % 8))); };
        for (const quint8 code : locks)
            ignore(code);
        for (const PasteKey key : own)
            ignore(codeOnX11(key));
        result.isUserKeyDown = down != std::array<quint8, 32>{};
    } else {
        result.isUserKeyDown = true; // not known
    }
    if (window != XCB_NONE)
        m_target = target;
    answer(result);
}

void PasteX11::setKey(PasteKey key, bool isDown)
{
    xcb_test_fake_input(m_x, isDown ? XCB_KEY_PRESS : XCB_KEY_RELEASE, codeOnX11(key), XCB_CURRENT_TIME, m_root, 0, 0, 0);
    xcb_flush(m_x);
}

void PasteX11::press(PasteKey key)
{
    if (m_down++ == 0) {
        QFile note(notePath());
        if (note.open(QIODevice::WriteOnly))
            note.write(qgetenv("DISPLAY"));
    }
    setKey(key, true);
}

void PasteX11::release(PasteKey key)
{
    setKey(key, false);
    if (--m_down > 0)
        return;
    // Only when the X server has it: what is still on its way goes with a program that is killed.
    (void)owned(xcb_get_input_focus_reply(m_x, xcb_get_input_focus(m_x), nullptr));
    QFile::remove(notePath());
}

void PasteX11::releaseLeftKeys()
{
    QFile note(notePath());
    if (!note.open(QIODevice::ReadOnly) || note.read(1'000) != qgetenv("DISPLAY"))
        return;
    for (const PasteKey key : {PasteKey::V, PasteKey::Insert, PasteKey::Shift, PasteKey::Ctrl})
        setKey(key, false);
    note.remove();
}

bool PasteX11::nativeEventFilter(const QByteArray& type, void* message, qintptr*)
{
    if (type != "xcb_generic_event_t")
        return false;
    const auto* event = static_cast<const xcb_generic_event_t*>(message);
    if ((event->response_type & ~0x80) == XCB_SELECTION_REQUEST) {
        const auto* request = reinterpret_cast<const xcb_selection_request_event_t*>(event);
        m_requestor = request->selection == m_clipboard ? request->requestor : quint32(XCB_NONE);
    } else if ((event->response_type & ~0x80) == XCB_PROPERTY_NOTIFY) {
        // KX11Extras says nothing when a new window gets the number of the one that was active before. It wants these events.
        const auto* property = reinterpret_cast<const xcb_property_notify_event_t*>(event);
        if (property->window == m_root && property->atom == m_activeWindow) {
            QTimer::singleShot(0, this, [this] {
                noteLastUsed();
                emit changed();
            });
        }
    }
    return false;
}

void PasteX11::findReader(const std::function<void(ReaderIs)>& answer)
{
    const quint32 window = m_target.window.toUInt();
    if (m_requestor == XCB_NONE || window == XCB_NONE) {
        answer(ReaderIs::Unknown);
    } else if (areOfOneClient(m_x, m_requestor, window)) {
        answer(ReaderIs::Target);
    } else {
        // After the data have gone out.
        QTimer::singleShot(0, this, [this, answer, requestor = m_requestor, target = m_target.pid] {
            const qint64 pid = processOf(m_x, requestor);
            answer(pid == 0 || target == 0 ? ReaderIs::Unknown : isAtOrBelow(pid, target) ? ReaderIs::Target : ReaderIs::Other);
        });
    }
}

} // namespace clip::app
