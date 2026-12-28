#pragma once

#include "hotkeys.hpp"

#include <memory>

class QWidget;

namespace clip::app {

// As long as it lives, keys pressed in the window of the widget reach only that window, and no hotkey of the desktop or of another
// program acts. Ends by itself if Clip crashes. Where the desktop does not allow it, nothing is held back.
class ShortcutHold {
public:
    ShortcutHold(QWidget* widget, Hotkeys::Kind kind);
    ~ShortcutHold();

private:
    class Means;
    class WaylandMeans;
    class X11Means;
    std::shared_ptr<Means> m_means; // one for each window: a second inhibitor for a surface would end the connection
};

} // namespace clip::app
