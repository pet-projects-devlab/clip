#pragma once

#include "active_programs.hpp"

#include <cstdint>

struct xcb_connection_t;

namespace clip::recorder {

// Names the program that has the clipboard of an X11 session, if its window is the active one. Both are known there, so
// a program without a window is never taken for another one.
class X11Programs {
public:
    explicit X11Programs(xcb_connection_t* x);

    struct Windows {
        WindowReport owner; // has the clipboard
        WindowReport active{.isWindow = false};
        bool areOfOneProgram = false;
    };
    // At a change of the clipboard, of the window that has it now. Quick, because the program may be closing.
    Windows look(uint32_t owner) const;
    // Their names. May have to read desktop entries.
    FoundProgram find(const Windows& windows);

private:
    WindowReport windowOf(uint32_t window) const;
    QByteArray property(uint32_t window, uint32_t name) const;

    xcb_connection_t* const m_x;
    WindowKinds m_kinds;
    uint32_t m_activeWindow;
    uint32_t m_desktopFile;
    uint32_t m_gtkId;
    uint32_t m_state;
    uint32_t m_skipTaskbar;
    uint32_t m_type;
    uint32_t m_desktopType;
};

} // namespace clip::recorder
