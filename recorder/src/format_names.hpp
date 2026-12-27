#pragma once

namespace clip::recorder {

inline constexpr char passwordMark[] = "x-kde-passwordManagerHint";
inline constexpr char ownMark[] = "application/x-clip-entry"; // set by clip
// Klipper's: what it puts back after a program has closed, and what it copies over from the mouse selection.
inline constexpr char refillMark[] = "application/x-kde-onlyReplaceEmpty";
inline constexpr char selectionMark[] = "application/x-kde-syncselection";

} // namespace clip::recorder
