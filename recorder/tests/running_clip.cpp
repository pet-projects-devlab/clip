#include "running_clip.hpp"

#include <xcb/xcb.h>

#include <cstdlib>
#include <functional>
#include <memory>

namespace clip::test {

int windowsOf(qint64 pid)
{
    struct Disconnect {
        void operator()(xcb_connection_t* display) const { xcb_disconnect(display); }
    };
    struct Free {
        void operator()(void* reply) const { std::free(reply); }
    };
    const std::unique_ptr<xcb_connection_t, Disconnect> display(xcb_connect(nullptr, nullptr));
    REQUIRE(xcb_connection_has_error(display.get()) == 0);
    const QByteArray property = "_NET_WM_PID";
    const std::unique_ptr<xcb_intern_atom_reply_t, Free> atom(xcb_intern_atom_reply(
        display.get(), xcb_intern_atom(display.get(), false, static_cast<uint16_t>(property.size()), property.constData()), nullptr));
    REQUIRE(atom);
    int count = 0;
    const std::function<void(xcb_window_t)> look = [&](xcb_window_t window) {
        const std::unique_ptr<xcb_get_property_reply_t, Free> owner(xcb_get_property_reply(
            display.get(), xcb_get_property(display.get(), false, window, atom->atom, XCB_ATOM_CARDINAL, 0, 1), nullptr));
        const std::unique_ptr<xcb_get_window_attributes_reply_t, Free> state(
            xcb_get_window_attributes_reply(display.get(), xcb_get_window_attributes(display.get(), window), nullptr));
        if (owner && xcb_get_property_value_length(owner.get()) == 4 && state && state->map_state == XCB_MAP_STATE_VIEWABLE &&
            *static_cast<const uint32_t*>(xcb_get_property_value(owner.get())) == pid)
            ++count;
        const std::unique_ptr<xcb_query_tree_reply_t, Free> tree(
            xcb_query_tree_reply(display.get(), xcb_query_tree(display.get(), window), nullptr));
        for (int i = 0; tree && i < xcb_query_tree_children_length(tree.get()); ++i)
            look(xcb_query_tree_children(tree.get())[i]);
    };
    look(xcb_setup_roots_iterator(xcb_get_setup(display.get())).data->root);
    return count;
}

} // namespace clip::test
