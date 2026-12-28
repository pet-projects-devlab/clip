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

// Without the folder and the ending of a desktop entry.
QString idIn(const QString& name)
{
    QString id = name.sliced(name.lastIndexOf(u'/') + 1);
    if (id.endsWith(u".desktop", Qt::CaseInsensitive))
        id.chop(8);
    return id;
}

bool isOfPlasma(const QString& name)
{
    QString id = idIn(name).toLower();
    if (id.startsWith(u"org.kde."))
        id.slice(8);
    constexpr std::array beginnings{u"kscreenlocker", u"ksmserver", u"ksplash"};
    return id == u"plasmashell" || id == u"krunner"
        || std::ranges::any_of(beginnings, [&](const char16_t* beginning) { return id.startsWith(QStringView(beginning)); });
}

// With what may be shown as the program: no title, and of Mono's programs only the program file.
WindowReport withoutTitle(const WindowReport& window, const DesktopEntries& entries)
{
    if (!window.process.isRunByMono && (!window.isNamedAfterTitle || entries.find(window.desktopFile, window.windowClass)))
        return window;
    WindowReport result = window;
    if (window.desktopFile.compare(window.windowClass, Qt::CaseInsensitive) == 0)
        result.desktopFile.clear();
    result.windowClass = window.process.isRunByMono ? window.process.name : QString();
    return result;
}

} // namespace

void ActivePrograms::add(Time time, Kind kind, const Program& program, const QStringList& names)
{
    m_reports.push_back({time, kind, program, names});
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
        if ((report.kind == Kind::Program || report.kind == Kind::Nameless) && end > from - afterPlasma) {
            for (const QString& name : QStringList{report.program.id} + report.names) {
                if (!name.isEmpty() && !found.possible.contains(name, Qt::CaseInsensitive))
                    found.possible << name;
            }
        }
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

QStringList namesOf(const WindowReport& window)
{
    QStringList names;
    // The id as it is too: "com.bitwarden.desktop" is the whole name of a program.
    for (const QString& name : {idIn(window.desktopFile), window.desktopFile, window.process.isRunByMono ? QString() : window.windowClass,
                                window.process.name}) {
        if (!name.isEmpty() && !name.contains(u'/') && !names.contains(name, Qt::CaseInsensitive))
            names << name;
    }
    return names;
}

std::pair<ActivePrograms::Kind, Program> kindOf(const WindowReport& reported, const DesktopEntries& entries)
{
    using Kind = ActivePrograms::Kind;
    const WindowReport window = withoutTitle(reported, entries);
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
