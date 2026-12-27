#pragma once

#include "clip/history_store.hpp"

#include <memory>

class QMimeData;

namespace clip::app {

// All formats of an entry, byte for byte. Files are offered for copying, never for moving.
std::unique_ptr<QMimeData> clipboardDataOf(const Entry& entry);
// Only the plain text, null if there is none.
std::unique_ptr<QMimeData> plainClipboardDataOf(const Entry& entry);

// Whether copying without formatting makes a difference.
bool hasFormattingToLeaveOut(const Entry& entry);

} // namespace clip::app
