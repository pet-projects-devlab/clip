#pragma once

#include <optional>

namespace clip::app {

// Answers `--version` and `--check` and gives the exit code; nothing if neither was asked for. Nothing else of Clip is
// touched. Codes of `--check`: 0 all is well, 1 clip and clip-recorder cannot work together, 3 they work, but do not fit
// the running Qt.
std::optional<int> selfCheck(int argc, char** argv);

} // namespace clip::app
