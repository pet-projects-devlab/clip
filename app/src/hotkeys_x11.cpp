#include "hotkey_rules.hpp"
#include "hotkeys.hpp"
#include "settings.hpp"

#include <QSocketNotifier>
#include <QTimer>

#include <xcb/xcb_keysyms.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <optional>
#include <set>
#include <utility>

namespace clip::app {

namespace {

constexpr xcb_keysym_t numLockSign = 0xff7f, winSign = 0xffeb, altSign = 0xffe9, firstFunctionSign = 0xffbe;

xcb_keysym_t signOf(int key)
{
    if (key >= Qt::Key_F1 && key <= Qt::Key_F12)
        return firstFunctionSign + static_cast<xcb_keysym_t>(key - Qt::Key_F1);
    switch (key) { // not those of the number pad, which have signs of their own
    case Qt::Key_Insert: return 0xff63;
    case Qt::Key_Delete: return 0xffff;
    case Qt::Key_Home: return 0xff50;
    case Qt::Key_End: return 0xff57;
    case Qt::Key_PageUp: return 0xff55;
    case Qt::Key_PageDown: return 0xff56;
    default: break;
    }
    // Qt has the number of the capital letter, else that of the sign itself.
    return static_cast<xcb_keysym_t>(key >= Qt::Key_A && key <= Qt::Key_Z ? key + ('a' - 'A') : key);
}

template <class T>
std::unique_ptr<T, decltype(&std::free)> owned(T* reply)
{
    return {reply, &std::free};
}

// Has a connection of its own, so the display gives all keys back when Clip ends, however it ends, and Qt's keyboard
// handling does not hide a change of the keymap.
class X11Hotkeys : public Hotkeys {
public:
    explicit X11Hotkeys(Settings& settings) : m_settings(settings), m_connection(xcb_connect(nullptr, nullptr))
    {
        for (Part& part : m_parts)
            part.wanted = settings.hotkey(part.function);
        if (xcb_connection_has_error(m_connection) != 0)
            return;
        m_root = xcb_setup_roots_iterator(xcb_get_setup(m_connection)).data->root;
        m_signs = xcb_key_symbols_alloc(m_connection);
        m_events = std::make_unique<QSocketNotifier>(xcb_get_file_descriptor(m_connection), QSocketNotifier::Read);
        connect(m_events.get(), &QSocketNotifier::activated, this, [this] { handleEvents(); });
        // A new keyboard or layout is told in several steps.
        m_newKeymap.setSingleShot(true);
        m_newKeymap.setInterval(100);
        connect(&m_newKeymap, &QTimer::timeout, this, &X11Hotkeys::begin);
        // After whoever made this has connected to the signals.
        QTimer::singleShot(0, this, &X11Hotkeys::begin);
    }
    ~X11Hotkeys() override
    {
        if (m_signs)
            xcb_key_symbols_free(m_signs);
        xcb_disconnect(m_connection);
    }

    Kind kind() const override { return Kind::X11; }
    HotkeyState state(Function function) const override { return m_parts[static_cast<std::size_t>(function)].state; }

protected:
    void apply(const Combinations& whole, Answered answered) override
    {
        for (Part& part : m_parts)
            part.wanted = whole.value(part.function);
        answered(m_signs ? grabAll() : Refusals());
        handleEvents(); // that have come with the answers
    }
    void keep(const Combinations& got) override { m_settings.setHotkeys(got); }

private:
    // A key with modifiers. Those that lock belong to it too, and X11 takes each set of them by itself.
    struct Grab {
        xcb_keycode_t code;
        uint16_t held;
        uint16_t numLock;
        bool operator==(const Grab&) const = default;
        std::array<uint16_t, 4> sets() const
        {
            return {held, static_cast<uint16_t>(held | XCB_MOD_MASK_LOCK), static_cast<uint16_t>(held | numLock),
                    static_cast<uint16_t>(held | XCB_MOD_MASK_LOCK | numLock)};
        }
    };
    using Sets = std::set<std::pair<xcb_keycode_t, uint16_t>>;
    struct Part {
        Function function;
        QKeySequence wanted = {};
        HotkeyState state = {};
        std::optional<Grab> grabbed = {};
        bool isHeld = false;
        std::optional<xcb_timestamp_t> released = {};
    };
    struct Masks {
        uint16_t win = XCB_MOD_MASK_4, alt = XCB_MOD_MASK_1, numLock = XCB_MOD_MASK_2;
    };

    // Where the sign is without Shift and AltGr, first of all in its usual place. On a keyboard without it that place counts,
    // and also for the point of the Russian layout, which stands where the English one has the slash.
    xcb_keycode_t codeOf(int key) const
    {
        const auto usual = static_cast<xcb_keycode_t>(usualPlaceOf(key));
        const auto gives = [&](int code, int sign) {
            for (const int column : {0, 2}) { // of the first two layouts; behind them come the signs with AltGr
                if (xcb_key_symbols_get_keysym(m_signs, static_cast<xcb_keycode_t>(code), column) == signOf(sign))
                    return true;
            }
            return false;
        };
        const auto has = [&](int code) { return gives(code, key); };
        if (key == Qt::Key_Slash && gives(usual, Qt::Key_Period))
            return usual;
        const xcb_setup_t* setup = xcb_get_setup(m_connection);
        for (int code = setup->min_keycode; !has(usual) && code <= setup->max_keycode; ++code) {
            if (has(code) && !(key == Qt::Key_Period && code == static_cast<int>(usualPlaceOf(Qt::Key_Slash))))
                return static_cast<xcb_keycode_t>(code);
        }
        return usual;
    }

    uint16_t maskOf(xcb_keysym_t sign, uint16_t usual) const
    {
        const auto codes = owned(xcb_key_symbols_get_keycode(m_signs, sign));
        const auto modifiers = owned(xcb_get_modifier_mapping_reply(m_connection, xcb_get_modifier_mapping(m_connection), nullptr));
        if (!codes || !modifiers)
            return usual;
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
        return usual;
    }

    Grab grabOf(const QKeySequence& keys) const
    {
        const Qt::KeyboardModifiers modifiers = keys[0].keyboardModifiers();
        uint16_t held = 0;
        for (const auto& [modifier, mask] : {std::pair(Qt::ControlModifier, uint16_t{XCB_MOD_MASK_CONTROL}), {Qt::ShiftModifier, uint16_t{XCB_MOD_MASK_SHIFT}},
                                             {Qt::AltModifier, m_masks.alt}, {Qt::MetaModifier, m_masks.win}}) {
            if (modifiers & modifier)
                held = static_cast<uint16_t>(held | mask);
        }
        return {codeOf(keys[0].key()), held, m_masks.numLock};
    }

    Sets grabbedSets() const
    {
        Sets result;
        for (const Part& part : m_parts) {
            if (!part.grabbed)
                continue;
            for (const uint16_t set : part.grabbed->sets())
                result.emplace(part.grabbed->code, set);
        }
        return result;
    }
    void release(const Sets& sets)
    {
        for (const auto& [code, set] : sets)
            xcb_ungrab_key(m_connection, code, m_root, set);
    }

    bool isGiven(const Grab& grab)
    {
        QList<xcb_void_cookie_t> requests;
        for (const uint16_t set : grab.sets())
            requests << xcb_grab_key_checked(m_connection, 0, m_root, set, grab.code, XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC);
        bool isTaken = false;
        for (const xcb_void_cookie_t& request : requests)
            isTaken = owned(xcb_request_check(m_connection, request)) || isTaken;
        return !isTaken;
    }

    // Brings every function to what is wanted for it, and tells which of them do not get it.
    Refusals grabAll()
    {
        const Sets before = grabbedSets();
        Sets tried;
        Refusals refused;
        m_masks = {maskOf(winSign, XCB_MOD_MASK_4), maskOf(altSign, XCB_MOD_MASK_1), maskOf(numLockSign, XCB_MOD_MASK_2)};
        // Those of Clip itself do not stand in the way of the new ones, so the old ones are given back afterwards.
        for (Part& part : m_parts) {
            const auto first = std::ranges::find(m_parts, part.wanted, &Part::wanted);
            const std::optional<Grab> earlier = part.grabbed;
            part.grabbed = part.wanted.isEmpty() || &*first != &part ? std::nullopt : std::optional(grabOf(part.wanted));
            if (part.grabbed != earlier) {
                part.isHeld = false;
                part.released.reset();
            }
            if (part.grabbed && part.grabbed != earlier && !isGiven(*part.grabbed)) {
                for (const uint16_t set : part.grabbed->sets()) // not only those that somebody else has
                    tried.emplace(part.grabbed->code, set);
                part.grabbed.reset();
            }
            part.state = {.works = part.grabbed ? part.wanted : QKeySequence(), .isTaken = !part.grabbed && !part.wanted.isEmpty(), .wanted = part.wanted};
            if (!part.state.isTaken)
                continue;
            if (&*first != &part)
                part.state.holder = first->function;
            refused[part.function] = {.isTaken = true, .holder = part.state.holder};
        }
        Sets old = before;
        old.merge(tried);
        for (const auto& set : grabbedSets())
            old.erase(set);
        release(old);
        xcb_flush(m_connection);
        return refused;
    }

    void begin()
    {
        std::array<HotkeyState, 4> before;
        std::ranges::transform(m_parts, before.begin(), &Part::state);
        grabAll();
        if (!std::ranges::equal(m_parts, before, {}, &Part::state))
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
        const int held = XCB_MOD_MASK_CONTROL | XCB_MOD_MASK_SHIFT | m_masks.alt | m_masks.win;
        for (Part& part : m_parts) {
            if (!part.grabbed || part.grabbed->code != event.detail || (event.state & held) != part.grabbed->held)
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
            if (part.grabbed && part.grabbed->code == event.detail)
                part.released = event.time;
        }
    }

    Settings& m_settings;
    xcb_connection_t* const m_connection;
    xcb_window_t m_root = 0;
    xcb_key_symbols_t* m_signs = nullptr;
    std::unique_ptr<QSocketNotifier> m_events;
    QTimer m_newKeymap;
    Masks m_masks;
    std::array<Part, 4> m_parts{Part{Function::Quick}, Part{Function::History}, Part{Function::Plain}, Part{Function::Pause}}; // in the order of Function
};

} // namespace

std::unique_ptr<Hotkeys> makeX11Hotkeys(Settings& settings)
{
    return std::make_unique<X11Hotkeys>(settings);
}

} // namespace clip::app
