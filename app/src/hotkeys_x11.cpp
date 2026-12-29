#include "hotkeys.hpp"

#include <QSocketNotifier>
#include <QTimer>

#include <xcb/xcb_keysyms.h>

#include <array>
#include <cstdlib>
#include <optional>

namespace clip::app {

namespace {

constexpr xcb_keysym_t numLockSign = 0xff7f;
constexpr uint16_t hotkeyModifiers = XCB_MOD_MASK_CONTROL | XCB_MOD_MASK_1;
constexpr uint16_t otherModifiers = XCB_MOD_MASK_SHIFT | XCB_MOD_MASK_4;

template <class T>
std::unique_ptr<T, decltype(&std::free)> owned(T* reply)
{
    return {reply, &std::free};
}

// Has a connection of its own, so the display gives all keys back when Clip ends, however it ends, and Qt's keyboard
// handling does not hide a change of the keymap.
class X11Hotkeys : public Hotkeys {
public:
    X11Hotkeys() : m_connection(xcb_connect(nullptr, nullptr))
    {
        if (xcb_connection_has_error(m_connection) != 0)
            return;
        m_root = xcb_setup_roots_iterator(xcb_get_setup(m_connection)).data->root;
        m_signs = xcb_key_symbols_alloc(m_connection);
        m_events = std::make_unique<QSocketNotifier>(xcb_get_file_descriptor(m_connection), QSocketNotifier::Read);
        connect(m_events.get(), &QSocketNotifier::activated, this, [this] { handleEvents(); });
        // A new keyboard or layout is told in several steps.
        m_newKeymap.setSingleShot(true);
        m_newKeymap.setInterval(100);
        connect(&m_newKeymap, &QTimer::timeout, this, [this] { grabAll(); });
        // After whoever made this has connected to the signals.
        QTimer::singleShot(0, this, [this] { grabAll(); });
    }
    ~X11Hotkeys() override
    {
        if (m_signs)
            xcb_key_symbols_free(m_signs);
        xcb_disconnect(m_connection);
    }

    Kind kind() const override { return Kind::X11; }
    HotkeyState state(Function function) const override
    {
        const auto place = static_cast<std::size_t>(function);
        return place < m_parts.size() ? m_parts[place].state : HotkeyState();
    }

private:
    struct Part {
        Function function;
        xcb_keysym_t sign;
        xcb_keycode_t usual; // its place on a keyboard whose layouts do not have the sign
        HotkeyState state;
        std::optional<xcb_keycode_t> grabbed;
        bool isHeld = false;
        std::optional<xcb_timestamp_t> released;
    };

    xcb_keycode_t codeOf(const Part& part) const
    {
        const xcb_setup_t* setup = xcb_get_setup(m_connection);
        for (int code = setup->min_keycode; code <= setup->max_keycode; ++code) {
            for (int column = 0; column < 8; ++column) { // two signs for each layout
                if (xcb_key_symbols_get_keysym(m_signs, static_cast<xcb_keycode_t>(code), column) == part.sign)
                    return static_cast<xcb_keycode_t>(code);
            }
        }
        return part.usual;
    }

    uint16_t numLock() const
    {
        const auto codes = owned(xcb_key_symbols_get_keycode(m_signs, numLockSign));
        const auto modifiers = owned(xcb_get_modifier_mapping_reply(m_connection, xcb_get_modifier_mapping(m_connection), nullptr));
        if (!codes || !modifiers)
            return XCB_MOD_MASK_2;
        const xcb_keycode_t* keys = xcb_get_modifier_mapping_keycodes(modifiers.get());
        for (int modifier = 0; modifier < 8; ++modifier) {
            for (int i = 0; i < modifiers->keycodes_per_modifier; ++i) {
                const xcb_keycode_t key = keys[modifier * modifiers->keycodes_per_modifier + i];
                for (const xcb_keycode_t* code = codes.get(); key != 0 && *code != XCB_NO_SYMBOL; ++code) {
                    if (*code == key)
                        return static_cast<uint16_t>(1U << modifier);
                }
            }
        }
        return XCB_MOD_MASK_2;
    }

    void release(Part& part)
    {
        if (part.grabbed)
            xcb_ungrab_key(m_connection, *part.grabbed, m_root, XCB_MOD_MASK_ANY);
        part.grabbed.reset();
        part.isHeld = false;
    }

    void grabAll()
    {
        const uint16_t lock = numLock();
        bool isChanged = false;
        for (Part& part : m_parts) {
            const xcb_keycode_t code = codeOf(part);
            if (part.grabbed == code && lock == m_numLock)
                continue;
            release(part);
            QList<xcb_void_cookie_t> requests;
            for (const uint16_t locks : {uint16_t{0}, uint16_t{XCB_MOD_MASK_LOCK}, lock, static_cast<uint16_t>(XCB_MOD_MASK_LOCK | lock)}) {
                requests << xcb_grab_key_checked(m_connection, 0, m_root, static_cast<uint16_t>(hotkeyModifiers | locks), code,
                                                 XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC);
            }
            bool isTaken = false;
            for (const xcb_void_cookie_t& request : requests)
                isTaken = owned(xcb_request_check(m_connection, request)) || isTaken;
            part.grabbed = code;
            if (isTaken)
                release(part); // of all four, not only of those that somebody else has
            const QKeySequence keys = defaultHotkey(part.function);
            const HotkeyState state{.works = isTaken ? QKeySequence() : keys, .isTaken = isTaken, .wanted = keys};
            isChanged = isChanged || state != part.state;
            part.state = state;
        }
        m_numLock = lock;
        xcb_flush(m_connection);
        if (isChanged)
            emit changed();
        handleEvents(); // that have come with the answers
    }

    void handleEvents()
    {
        while (const auto event = owned(xcb_poll_for_event(m_connection))) {
            switch (event->response_type & 0x7f) {
            case XCB_KEY_PRESS: keyPressed(*reinterpret_cast<xcb_key_press_event_t*>(event.get())); break;
            case XCB_KEY_RELEASE: keyReleased(*reinterpret_cast<xcb_key_release_event_t*>(event.get())); break;
            case XCB_MAPPING_NOTIFY:
                xcb_refresh_keyboard_mapping(m_signs, reinterpret_cast<xcb_mapping_notify_event_t*>(event.get()));
                m_newKeymap.start();
                break;
            default: break;
            }
        }
        if (xcb_connection_has_error(m_connection) != 0)
            m_events->setEnabled(false); // the display has gone, and Clip will follow
    }

    void keyPressed(const xcb_key_press_event_t& event)
    {
        for (Part& part : m_parts) {
            if (part.grabbed != event.detail || (event.state & (hotkeyModifiers | otherModifiers)) != hotkeyModifiers)
                continue;
            // A held key is told as releases and presses in pairs of the same time.
            const bool isRepeat = part.isHeld && (!part.released || *part.released == event.time);
            part.isHeld = true;
            part.released.reset();
            if (!isRepeat)
                emit pressed(part.function);
        }
    }

    void keyReleased(const xcb_key_release_event_t& event)
    {
        for (Part& part : m_parts) {
            if (part.grabbed == event.detail)
                part.released = event.time;
        }
    }

    xcb_connection_t* const m_connection;
    xcb_window_t m_root = 0;
    xcb_key_symbols_t* m_signs = nullptr;
    std::unique_ptr<QSocketNotifier> m_events;
    QTimer m_newKeymap;
    uint16_t m_numLock = 0;
    // In the order of Function. Pasting without formatting has no combination here.
    std::array<Part, 2> m_parts{Part{Function::Quick, 'v', 55, {}, {}, false, {}}, Part{Function::History, 'h', 43, {}, {}, false, {}}};
};

} // namespace

std::unique_ptr<Hotkeys> makeX11Hotkeys()
{
    return std::make_unique<X11Hotkeys>();
}

} // namespace clip::app
