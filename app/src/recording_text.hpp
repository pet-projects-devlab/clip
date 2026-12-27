#pragma once

#include "recording.hpp"
#include "wording.hpp"

namespace clip::app {

// Whether copies are recorded, and why not. The window and the tray say the same.
QString recordingText(const Recording& recording, const Wording& wording);

// Copies that are not or not completely in the history; empty if there are none.
QString reportText(const Recording::Report& report, const Wording& wording);

} // namespace clip::app
