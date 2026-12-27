#pragma once

#include <QColor>
#include <QIcon>

namespace clip::app {

enum class Icon { Text, Link, Image, File, Search, Pin, Clock, Copy, Trash, Chevron, Close, Warning, Pause, Resume, Menu };

// Drawn anew for every size and scale, so it is always sharp.
QIcon icon(Icon name, const QColor& colour);
QIcon programIcon();

} // namespace clip::app
