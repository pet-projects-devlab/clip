#pragma once

#include "hotkeys.hpp"

#include <functional>
#include <memory>

class QWidget;

namespace clip::app {

// As long as it lives, keys pressed in the window of the widget reach only that window, and no hotkey of the desktop or of another
// program acts. Ends by itself if Clip crashes. Where the desktop does not allow it, nothing is held back.
class ShortcutHold {
public:
    // `rest`: what does it on GNOME, called with true and at the end with false.
    ShortcutHold(QWidget* widget, Hotkeys::Kind kind, std::function<void(bool)> rest = {});
    ~ShortcutHold();

private:
    class Means;
    class WaylandMeans;
    class X11Means;
    class GnomeMeans;
    std::shared_ptr<Means> m_means; // one for each window: a second inhibitor for a surface would end the connection
};

} // namespace clip::app
