#include "active_programs.hpp"

#include <algorithm>
#include <array>
#include <vector>

namespace clip::recorder {

using namespace std::chrono_literals;

namespace {

constexpr auto uncertainty = 50ms; // a program may copy and close at once
constexpr auto afterPlasma = 500ms; // an older entry may have been chosen in a popup
constexpr auto betweenWindows = 100ms; // KWin 6.3 reports "no window" at every change
constexpr auto kept = 15s;
constexpr int readAgainMs = 5'000;

bool isOfPlasma(const QString& name)
{
    QString id = name.sliced(name.lastIndexOf(u'/') + 1).toLower();
    if (id.endsWith(u".desktop"))
        id.chop(8);
    if (id.startsWith(u"org.kde."))
        id.slice(8);
    constexpr std::array beginnings{u"kscreenlocker", u"ksmserver", u"ksplash"};
    return id == u"plasmashell" || id == u"krunner"
        || std::ranges::any_of(beginnings, [&](const char16_t* beginning) { return id.startsWith(QStringView(beginning)); });
}

} // namespace

void ActivePrograms::add(Time time, Kind kind, const Program& program)
{
    m_reports.push_back({time, kind, program});
    while (m_reports.size() > 1 && m_reports[1].time < time - kept)
        m_reports.pop_front();
}

FoundProgram ActivePrograms::find(Time from, Time to, const char** why) const
{
    FoundProgram found;
    const auto decide = [&](const char* rule) {
        if (why)
            *why = rule;
    };
    std::vector<Report> reports; // without a short "no window"
    for (std::size_t i = 0; i < m_reports.size() && m_reports[i].time <= to; ++i) {
        const Report& report = m_reports[i];
        const Time end = i + 1 < m_reports.size() ? std::min(m_reports[i + 1].time, to + 1ns) : to + 1ns;
        if (report.kind == Kind::Program && end > from - afterPlasma && !found.possible.contains(report.program.id))
            found.possible << report.program.id;
        if (!reports.empty() && reports.back().kind == Kind::None) {
            if (report.kind == Kind::None)
                continue; // it goes on
            if (report.kind != Kind::Lost && report.time - reports.back().time < betweenWindows)
                reports.pop_back();
        }
        reports.push_back(report);
    }

    const Report* only = nullptr;
    for (std::size_t i = 0; i < reports.size(); ++i) {
        const Report& report = reports[i];
        const Time end = i + 1 < reports.size() ? reports[i + 1].time : Time::max();
        if (report.kind == Kind::Plasma && end > from - afterPlasma) {
            decide("a window of Plasma was active");
            return found;
        }
        if (end <= from - uncertainty)
            continue;
        if (report.kind != Kind::Program) {
            decide(report.kind == Kind::None ? "no window was active" : report.kind == Kind::Lost ? "KWin has gone" : "a window without a program was active");
            return found;
        }
        if (only ? report.program.id != only->program.id : report.time > from - uncertainty) {
            decide("the active program changed");
            return found;
        }
        only = &report;
    }
    decide(only ? "active" : "nothing was reported");
    if (only)
        found.program = only->program;
    return found;
}

std::pair<ActivePrograms::Kind, Program> kindOf(const WindowReport& window, const DesktopEntries& entries)
{
    using Kind = ActivePrograms::Kind;
    if (!window.isWindow)
        return {Kind::None, {}};
    if (window.isDesktop || isOfPlasma(window.desktopFile) || isOfPlasma(window.windowClass))
        return {Kind::Plasma, {}};
    if (window.isHiddenFromTaskbar) {
        const DesktopEntry* entry = entries.find(window.desktopFile, window.windowClass);
        if (!entry || entry->isHidden)
            return {Kind::Nameless, {}};
    }
    const std::optional<Program> program = entries.programFor(window.desktopFile, window.windowClass);
    return program ? std::pair(Kind::Program, *program) : std::pair(Kind::Nameless, Program());
}

void WindowKinds::read()
{
    m_entries = DesktopEntries::read();
    m_sinceReading.start();
}

std::pair<ActivePrograms::Kind, Program> WindowKinds::of(const WindowReport& window)
{
    if (window.isWindow && !m_entries.find(window.desktopFile, window.windowClass) && m_sinceReading.hasExpired(readAgainMs)
        && m_entries.isOutdated())
        read();
    return kindOf(window, m_entries);
}

} // namespace clip::recorder
