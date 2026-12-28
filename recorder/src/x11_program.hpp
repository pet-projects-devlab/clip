#pragma once

#include "active_programs.hpp"

#include <QHash>

#include <cstdint>
#include <mutex>
#include <optional>
#include <thread>

struct xcb_connection_t;

namespace clip::recorder {

// The process of a window as the X server knows it, 0 for one on another computer.
qint64 processOf(xcb_connection_t* x, uint32_t window);

// Names the program that has the clipboard of an X11 session, if its window is the active one. Both are known there, so
// a program without a window is never taken for another one.
class X11Programs {
public:
    explicit X11Programs(xcb_connection_t* x);
    ~X11Programs();
    X11Programs(const X11Programs&) = delete;
    X11Programs& operator=(const X11Programs&) = delete;

    // Hears by itself of each window that becomes active, also while the clipboard is read: in a thread of its own, over a
    // connection of its own to the display of this process.
    void watch();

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
    uint32_t noteActive(uint32_t time); // that window; 0: from now on, and nothing is known of before
    qsizetype noted() const
    {
        const std::scoped_lock lock(m_mutex);
        return m_noted.size();
    }
    // Their names. May have to read desktop entries.
    FoundProgram find(const Windows& windows);

private:
    struct Noted {
        WindowReport window;
        std::optional<uint32_t> end; // when another one became active; none for the last
    };

    uint32_t activeWindow() const;
    void forgetBefore(uint32_t time); // under the lock
    void forgetAll();
    WindowReport windowOf(uint32_t window);
    QByteArray property(uint32_t window, uint32_t name) const;

    xcb_connection_t* const m_x;
    WindowKinds m_kinds;
    mutable std::mutex m_mutex;
    QList<Noted> m_noted; // under it; of the last seconds, in their order
    QHash<uint32_t, QString> m_titles; // under it; classes that were the title of the window, by its number
    int m_stop = -1; // written to at the end of the thread
    std::thread m_thread;
    uint32_t m_activeWindow;
    uint32_t m_title;
    uint32_t m_desktopFile;
    uint32_t m_gtkId;
    uint32_t m_state;
    uint32_t m_skipTaskbar;
    uint32_t m_type;
    uint32_t m_desktopType;
};

} // namespace clip::recorder
