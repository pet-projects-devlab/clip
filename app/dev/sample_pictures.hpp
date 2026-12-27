#pragma once

#include <QByteArray>
#include <QSize>

namespace clip::app {

// Drawn pictures in place of real ones, those of the mockups among them.
enum class SamplePicture { Lake, Screenshot, Chat, Scheme, Logo, Dot };
QByteArray drawnPicture(SamplePicture picture, QSize size); // as PNG

} // namespace clip::app
