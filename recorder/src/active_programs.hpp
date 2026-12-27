#pragma once

#include "clipboard_source.hpp"
#include "desktop_entries.hpp"

#include <chrono>
#include <deque>
#include <utility>

namespace clip::recorder {

// The windows that were active in the last seconds, and which of them a copy came from. A wrong name is worse than none.
class ActivePrograms {
public:
    using Time = std::chrono::steady_clock::time_point;
    enum class Kind {
        None, // no window
        Plasma, // the desktop itself
        Nameless, // a window that says nothing about a program
        Program,
        Lost // the desktop reports no more
    };

    // The times never go back.
    void add(Time time, Kind kind, const Program& program = {});
    // Of a copy that was made between these two moments. Everything reported before the second one is there.
    FoundProgram find(Time from, Time to) const;
    qsizetype size() const { return static_cast<qsizetype>(m_reports.size()); }

private:
    struct Report {
        Time time;
        Kind kind;
        Program program; // only of Kind::Program
    };

    std::deque<Report> m_reports;
};

// What the desktop tells about the active window.
struct WindowReport {
    QString desktopFile = {};
    QString windowClass = {};
    bool isHiddenFromTaskbar = false;
    bool isDesktop = false;
    bool isWindow = true; // false: none is active
};

std::pair<ActivePrograms::Kind, Program> kindOf(const WindowReport& window, const DesktopEntries& entries);

} // namespace clip::recorder
