#pragma once

#include "desktop_entries.hpp"
#include "paste_desktop.hpp"

namespace clip::app {

// What Clip may do with a window.
struct PasteRule {
    enum class Kind {
        Refused, // it is never a target: Clip itself, parts of the desktop, dialogs for passwords
        CopyOnly, // it has no keys for pasting that Clip could press
        Paste,
        PasteTerminal
    };
    Kind kind = Kind::Refused;
    PasteKeys keys = PasteKeys::CtrlV;
    QString name; // of the program, for the user

    bool canPaste() const { return kind == Kind::Paste || kind == Kind::PasteTerminal; }
};

PasteRule ruleFor(const QString& program, const QString& windowClass, bool isSkippedByTaskbar, const recorder::DesktopEntries& entries);

} // namespace clip::app
