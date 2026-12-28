#pragma once

#include "recording.hpp"
#include "wording.hpp"

namespace clip::app {

// Whether copies are recorded, and why not. The window and the tray say the same.
QString recordingText(const Recording& recording, const Wording& wording);
// That exclusions do nothing because programs cannot be named, and what helps; empty if they can, or if that is not certain.
QString namelessText(const Recording& recording, const Wording& wording);

// Only the reason, for the end of a sentence. Nothing is recorded because of it.
QString recordingTrouble(const Recording& recording, const Wording& wording);

// Why GNOME's extension does not work, and what to do.
QString extensionText(const GnomeExtension::Reason& reason, const Wording& wording);

// Copies that are not or not completely in the history; empty if there are none.
QString reportText(const Recording::Report& report, const Wording& wording);

} // namespace clip::app
