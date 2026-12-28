#pragma once

#include "active_programs.hpp"

#include <cstdint>
#include <optional>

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
        QList<WindowReport> before = {}; // active in the half second before the change, or after it
    };
    // At a change of the clipboard, of the window that has it now. Quick, because the program may be closing. The time is that
    // of the X server; without it only the windows of now count.
    Windows look(uint32_t owner, std::optional<uint32_t> changedAt = {});
    // Another window is the active one since this time of the X server. What it is has to be known when it has closed.
    void noteActive(uint32_t time);
    qsizetype noted() const { return m_noted.size(); }
    // Their names. May have to read desktop entries.
    FoundProgram find(const Windows& windows);

private:
    struct Noted {
        WindowReport window;
        std::optional<uint32_t> end; // when another one became active; none for the last
    };

    uint32_t activeWindow() const;
    void forgetBefore(uint32_t time);
    WindowReport windowOf(uint32_t window) const;
    QByteArray property(uint32_t window, uint32_t name) const;

    xcb_connection_t* const m_x;
    WindowKinds m_kinds;
    QList<Noted> m_noted; // of the last seconds, in their order
    uint32_t m_activeWindow;
    uint32_t m_desktopFile;
    uint32_t m_gtkId;
    uint32_t m_state;
    uint32_t m_skipTaskbar;
    uint32_t m_type;
    uint32_t m_desktopType;
};

} // namespace clip::recorder
