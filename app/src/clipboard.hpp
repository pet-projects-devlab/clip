#pragma once

#include "clip/history_store.hpp"

#include <memory>

class QMimeData;

namespace clip::app {

// All formats of an entry, byte for byte. Files are offered for copying, never for moving.
std::unique_ptr<QMimeData> clipboardDataOf(const Entry& entry);
// Only the plain text, null if there is none.
std::unique_ptr<QMimeData> plainClipboardDataOf(const Entry& entry);

// The paths of its files as plain text, one in a line. The address stands for a file that is not on this computer, and
// for a path that would not be one line of text; pasted into a terminal it could be a command.
std::unique_ptr<QMimeData> pathsDataOf(const Entry& entry);

// Whether copying without formatting makes a difference.
bool hasFormattingToLeaveOut(const Entry& entry);

} // namespace clip::app
