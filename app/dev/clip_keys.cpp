// Presses keys as a keyboard does, for the tests: through KWin's own protocol for that, or with --x11 through XTEST.
//   clip-keys [--x11] <token>...
// ctrl+alt+v presses and releases, down:ctrl and up:ctrl do half of it, wait:200 waits so many milliseconds.
// click:300,200 presses the left button of the mouse there.
// repeat:enter sends, on X11, only the release of the pair by which a held key repeats: a slow program can see it alone for a moment.
// A name stands for the place of the key on an English keyboard, whatever the layout is.
#include "fake-input-client.h"

#include <xcb/xcb.h>
#include <xcb/xtest.h>

#include <linux/input-event-codes.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace std::chrono_literals;

const std::map<std::string, unsigned> keys{
    {"a", KEY_A}, {"b", KEY_B}, {"c", KEY_C}, {"d", KEY_D}, {"e", KEY_E}, {"f", KEY_F}, {"g", KEY_G}, {"h", KEY_H}, {"i", KEY_I},
    {"j", KEY_J}, {"k", KEY_K}, {"l", KEY_L}, {"m", KEY_M}, {"n", KEY_N}, {"o", KEY_O}, {"p", KEY_P}, {"q", KEY_Q}, {"r", KEY_R},
    {"s", KEY_S}, {"t", KEY_T}, {"u", KEY_U}, {"v", KEY_V}, {"w", KEY_W}, {"x", KEY_X}, {"y", KEY_Y}, {"z", KEY_Z},
    {"1", KEY_1}, {"2", KEY_2}, {"3", KEY_3}, {"4", KEY_4}, {"5", KEY_5}, {"6", KEY_6}, {"7", KEY_7}, {"8", KEY_8}, {"9", KEY_9},
    {"grave", KEY_GRAVE}, {"minus", KEY_MINUS}, {"equal", KEY_EQUAL}, {"bracketleft", KEY_LEFTBRACE}, {"bracketright", KEY_RIGHTBRACE},
    {"backslash", KEY_BACKSLASH}, {"semicolon", KEY_SEMICOLON}, {"apostrophe", KEY_APOSTROPHE}, {"comma", KEY_COMMA}, {"slash", KEY_SLASH},
    {"f1", KEY_F1}, {"f2", KEY_F2}, {"f3", KEY_F3}, {"f5", KEY_F5}, {"f6", KEY_F6}, {"f7", KEY_F7}, {"f8", KEY_F8}, {"f9", KEY_F9},
    {"f10", KEY_F10}, {"f11", KEY_F11}, {"f12", KEY_F12}, {"rightctrl", KEY_RIGHTCTRL}, {"altgr", KEY_RIGHTALT},
    {"0", KEY_0}, {"space", KEY_SPACE}, {"enter", KEY_ENTER}, {"esc", KEY_ESC}, {"tab", KEY_TAB}, {"backspace", KEY_BACKSPACE},
    {"up", KEY_UP}, {"down", KEY_DOWN}, {"left", KEY_LEFT}, {"right", KEY_RIGHT}, {"home", KEY_HOME}, {"end", KEY_END},
    {"pageup", KEY_PAGEUP}, {"pagedown", KEY_PAGEDOWN}, {"ctrl", KEY_LEFTCTRL}, {"shift", KEY_LEFTSHIFT}, {"alt", KEY_LEFTALT},
    {"meta", KEY_LEFTMETA}, {"insert", KEY_INSERT}, {"delete", KEY_DELETE}, {"f4", KEY_F4}, {"dot", KEY_DOT}, {"capslock", KEY_CAPSLOCK}, {"numlock", KEY_NUMLOCK},
    {"kp0", KEY_KP0}, {"kpdot", KEY_KPDOT}, {"kp1", KEY_KP1}, {"kp3", KEY_KP3}, {"kp7", KEY_KP7}, {"kp9", KEY_KP9}, // of the number pad
};

[[noreturn]] void refuse(const std::string& why, int code = 64)
{
    std::fprintf(stderr, "clip-keys: %s\n", why.c_str());
    std::exit(code);
}

unsigned codeOf(const std::string& name)
{
    const auto key = keys.find(name);
    if (key == keys.end())
        refuse("no key " + name);
    return key->second;
}

class Keyboard {
public:
    virtual ~Keyboard() = default;
    virtual void set(unsigned key, bool isDown) = 0; // returns when the other side has it
    virtual void click(int x, int y) = 0;
    virtual void sendRelease(unsigned) { refuse("only X11 repeats keys"); } // while the key stays down
};

class WaylandKeyboard : public Keyboard {
public:
    WaylandKeyboard() : m_display(wl_display_connect(nullptr))
    {
        if (!m_display)
            refuse("no Wayland display", 1);
        m_registry = wl_display_get_registry(m_display);
        static constexpr wl_registry_listener listener{
            [](void* self, wl_registry* registry, uint32_t name, const char* interface, uint32_t version) {
                if (std::strcmp(interface, org_kde_kwin_fake_input_interface.name) == 0 && version >= 4)
                    static_cast<WaylandKeyboard*>(self)->m_input =
                        static_cast<org_kde_kwin_fake_input*>(wl_registry_bind(registry, name, &org_kde_kwin_fake_input_interface, 4));
            },
            [](void*, wl_registry*, uint32_t) {}};
        wl_registry_add_listener(m_registry, &listener, this);
        wl_display_roundtrip(m_display);
        if (!m_input)
            refuse("this desktop does not take keys from programs", 1);
        org_kde_kwin_fake_input_authenticate(m_input, "clip-keys", "tests");
        wl_display_roundtrip(m_display);
    }
    ~WaylandKeyboard() override
    {
        org_kde_kwin_fake_input_destroy(m_input);
        wl_registry_destroy(m_registry);
        wl_display_disconnect(m_display);
    }
    void set(unsigned key, bool isDown) override
    {
        org_kde_kwin_fake_input_keyboard_key(m_input, key, isDown ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED);
        if (wl_display_roundtrip(m_display) < 0)
            refuse("the connection broke", 1);
    }
    void click(int x, int y) override
    {
        org_kde_kwin_fake_input_pointer_motion_absolute(m_input, wl_fixed_from_int(x), wl_fixed_from_int(y));
        for (const auto state : {WL_POINTER_BUTTON_STATE_PRESSED, WL_POINTER_BUTTON_STATE_RELEASED})
            org_kde_kwin_fake_input_button(m_input, BTN_LEFT, state);
        if (wl_display_roundtrip(m_display) < 0)
            refuse("the connection broke", 1);
    }

private:
    wl_display* const m_display;
    wl_registry* m_registry = nullptr;
    org_kde_kwin_fake_input* m_input = nullptr;
};

class X11Keyboard : public Keyboard {
public:
    X11Keyboard() : m_x(xcb_connect(nullptr, nullptr))
    {
        if (xcb_connection_has_error(m_x))
            refuse("no X display", 1);
    }
    ~X11Keyboard() override { xcb_disconnect(m_x); }
    void set(unsigned key, bool isDown) override
    {
        constexpr unsigned offset = 8; // between the numbers of the kernel and those of X11
        const xcb_void_cookie_t request = xcb_test_fake_input_checked(m_x, isDown ? XCB_KEY_PRESS : XCB_KEY_RELEASE,
                                                                      static_cast<uint8_t>(key + offset), XCB_CURRENT_TIME, XCB_NONE, 0, 0, 0);
        const std::unique_ptr<xcb_generic_error_t, decltype(&std::free)> error(xcb_request_check(m_x, request), &std::free);
        if (error || xcb_connection_has_error(m_x))
            refuse("X11 has not taken the key", 1);
    }
    void click(int x, int y) override
    {
        const xcb_window_t root = xcb_setup_roots_iterator(xcb_get_setup(m_x)).data->root;
        xcb_test_fake_input(m_x, XCB_MOTION_NOTIFY, 0, XCB_CURRENT_TIME, root, static_cast<int16_t>(x), static_cast<int16_t>(y), 0);
        xcb_test_fake_input(m_x, XCB_BUTTON_PRESS, 1, XCB_CURRENT_TIME, XCB_NONE, 0, 0, 0);
        const xcb_void_cookie_t last = xcb_test_fake_input_checked(m_x, XCB_BUTTON_RELEASE, 1, XCB_CURRENT_TIME, XCB_NONE, 0, 0, 0);
        const std::unique_ptr<xcb_generic_error_t, decltype(&std::free)> error(xcb_request_check(m_x, last), &std::free);
        if (error || xcb_connection_has_error(m_x))
            refuse("X11 has not taken the click", 1);
    }
    void sendRelease(unsigned key) override
    {
        const std::unique_ptr<xcb_get_input_focus_reply_t, decltype(&std::free)> focus(
            xcb_get_input_focus_reply(m_x, xcb_get_input_focus(m_x), nullptr), &std::free);
        if (!focus)
            refuse("X11 does not say who has the keyboard", 1);
        xcb_key_release_event_t event{};
        event.response_type = XCB_KEY_RELEASE;
        event.detail = static_cast<uint8_t>(key + 8);
        event.root = xcb_setup_roots_iterator(xcb_get_setup(m_x)).data->root;
        event.event = focus->focus;
        event.same_screen = 1;
        xcb_send_event(m_x, 0, focus->focus, XCB_EVENT_MASK_NO_EVENT, reinterpret_cast<const char*>(&event));
        xcb_flush(m_x);
    }

private:
    xcb_connection_t* const m_x;
};

std::vector<unsigned> codesOf(const std::string& names)
{
    std::vector<unsigned> codes;
    std::size_t begin = 0;
    for (std::size_t end = 0; end != std::string::npos; begin = end + 1) {
        end = names.find('+', begin);
        codes.push_back(codeOf(names.substr(begin, end - begin)));
    }
    return codes;
}

} // namespace

int main(int argc, char** argv)
{
    std::vector<std::string> tokens(argv + 1, argv + argc);
    const bool isX11 = !tokens.empty() && tokens.front() == "--x11";
    if (isX11)
        tokens.erase(tokens.begin());
    if (tokens.empty())
        refuse("no keys");
    const std::unique_ptr<Keyboard> keyboard = isX11 ? std::unique_ptr<Keyboard>(std::make_unique<X11Keyboard>()) : std::make_unique<WaylandKeyboard>();
    const auto set = [&](unsigned key, bool isDown) {
        keyboard->set(key, isDown);
        std::this_thread::sleep_for(5ms);
    };
    for (const std::string& token : tokens) {
        if (token.starts_with("wait:")) {
            std::this_thread::sleep_for(std::chrono::milliseconds(std::atoi(token.c_str() + 5)));
        } else if (token.starts_with("click:")) {
            int x = 0, y = 0;
            if (std::sscanf(token.c_str(), "click:%d,%d", &x, &y) != 2)
                refuse("no place in " + token);
            keyboard->click(x, y);
        } else if (token.starts_with("repeat:")) {
            keyboard->sendRelease(codeOf(token.substr(7)));
        } else if (token.starts_with("down:") || token.starts_with("up:")) {
            const bool isDown = token.starts_with("down:");
            for (const unsigned key : codesOf(token.substr(isDown ? 5 : 3)))
                set(key, isDown);
        } else {
            const std::vector<unsigned> codes = codesOf(token);
            for (const unsigned key : codes)
                set(key, true);
            for (auto key = codes.rbegin(); key != codes.rend(); ++key)
                set(*key, false);
        }
    }
    return 0;
}
