#include "active_programs.hpp"
#include "history_fixture.hpp" // readable values

#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QTemporaryDir>

#include <set>

using namespace clip;
using namespace clip::recorder;
using namespace std::chrono_literals;

namespace {

using Kind = ActivePrograms::Kind;
using Time = ActivePrograms::Time;

const Time start = Time(1'000'000ms);
const Program kate{"org.kde.kate", "Kate"}, firefox{"firefox", "Firefox"};

struct Report {
    int at; // in ms
    Kind kind = Kind::Program;
    Program program = {};
};

ActivePrograms with(const QList<Report>& reports)
{
    ActivePrograms programs;
    for (const Report& report : reports)
        programs.add(start + std::chrono::milliseconds(report.at), report.kind, report.program);
    return programs;
}

// Of a copy at 10 s, whose answer came 1 ms later.
FoundProgram around(const QList<Report>& reports, int from = 10'000, int to = 10'001)
{
    return with(reports).find(start + std::chrono::milliseconds(from), start + std::chrono::milliseconds(to));
}

std::set<QString> possible(const FoundProgram& found)
{
    const std::set<QString> ids(found.possible.begin(), found.possible.end());
    CHECK(static_cast<qsizetype>(ids.size()) == found.possible.size()); // none twice
    return ids;
}

DesktopEntries entries()
{
    static const QTemporaryDir folder;
    const auto write = [](const QString& name, const QByteArray& lines) {
        QFile file(folder.filePath(name + ".desktop"));
        REQUIRE(file.open(QIODevice::WriteOnly));
        file.write("[Desktop Entry]\nType=Application\n" + lines);
    };
    write("org.kde.yakuake", "Name=Yakuake\n");
    write("org.kde.xwaylandvideobridge", "Name=Bridge\nNoDisplay=true\n");
    write("org.kde.plasmashell", "Name=Plasma\nNoDisplay=true\n");
    write("org.kde.krunner", "Name=KRunner\n");
    return DesktopEntries::read({folder.path()}, {"en"});
}

} // namespace

TEST_CASE("No program to name")
{
    const DesktopEntries known = entries();
    struct Case { WindowReport window; Kind kind; };
    for (const Case& c : {Case{{.isWindow = false}, Kind::None},
                          Case{{.windowClass = "plasmashell", .isDesktop = true}, Kind::Plasma},
                          Case{{.desktopFile = "org.kde.yakuake", .isDesktop = true}, Kind::Plasma},
                          Case{{.desktopFile = "org.kde.plasmashell", .windowClass = "plasmashell"}, Kind::Plasma},
                          Case{{.desktopFile = "org.kde.Plasmashell.desktop"}, Kind::Plasma},
                          Case{{.windowClass = "KRunner"}, Kind::Plasma},
                          Case{{.desktopFile = "org.kde.krunner"}, Kind::Plasma},
                          Case{{.windowClass = "kscreenlocker_greet"}, Kind::Plasma},
                          Case{{.desktopFile = "org.kde.kscreenlocker_greet"}, Kind::Plasma},
                          Case{{.windowClass = "ksmserver-logout-greeter"}, Kind::Plasma},
                          Case{{.windowClass = "ksplashqml"}, Kind::Plasma},
                          Case{{.desktopFile = "org.kde.xwaylandvideobridge", .isHiddenFromTaskbar = true}, Kind::Nameless},
                          Case{{.windowClass = "unheard-of", .isHiddenFromTaskbar = true}, Kind::Nameless},
                          Case{{}, Kind::Nameless}}) {
        INFO(c.window.desktopFile.toStdString() << " / " << c.window.windowClass.toStdString());
        const auto [kind, program] = kindOf(c.window, known);
        CHECK(kind == c.kind);
        CHECK(program == Program());
        const FoundProgram found = around({{1'000, kind, program}});
        CHECK_FALSE(found.program);
        CHECK(found.possible.isEmpty());
    }
    CHECK_FALSE(around({}).program); // nothing has been reported yet
    CHECK_FALSE(around({{11'000, Kind::Program, kate}}).program);
}

TEST_CASE("Hidden window with a desktop entry")
{
    const auto [kind, program] = kindOf({.desktopFile = "org.kde.yakuake", .isHiddenFromTaskbar = true}, entries());
    CHECK(kind == Kind::Program);
    CHECK(program == Program{"org.kde.yakuake", "Yakuake"});
    CHECK(around({{1'000, kind, program}}).program == program);
    // An ordinary window needs no entry.
    CHECK(kindOf({.windowClass = "XTerm"}, entries()).second == Program{"XTerm", "XTerm"});
}

TEST_CASE("Program changes around the copy")
{
    const auto changed = [](int at) { return around({{1'000, Kind::Program, kate}, {at, Kind::Program, firefox}}).program; };
    CHECK_FALSE(changed(9'970));
    CHECK_FALSE(changed(10'001));
    CHECK_FALSE(changed(9'951));
    CHECK(changed(9'949) == firefox);
    CHECK(changed(10'002) == kate); // reported after the answer
    CHECK_FALSE(around({{1'000, Kind::Program, kate}, {9'980, Kind::Program, firefox}, {9'990, Kind::Program, kate}}).program); // there and back
    CHECK_FALSE(around({{1'000, Kind::Program, kate}, {9'980, Kind::Nameless}, {9'990, Kind::Program, kate}}).program);
}

TEST_CASE("Two windows of one program")
{
    CHECK(around({{1'000, Kind::Program, kate}, {9'970, Kind::None}, {9'973, Kind::Program, kate}}).program == kate);
    // Another program in between, or "no window" that lasts, is no such change.
    CHECK_FALSE(around({{1'000, Kind::Program, kate}, {9'970, Kind::None}, {9'973, Kind::Program, firefox}}).program);
    CHECK_FALSE(around({{1'000, Kind::Program, kate}, {9'880, Kind::None}, {9'990, Kind::Program, kate}}).program);
    CHECK_FALSE(around({{1'000, Kind::Program, kate}, {9'990, Kind::None}}).program);
    CHECK_FALSE(around({{1'000, Kind::Program, kate}, {9'990, Kind::None}, {10'020, Kind::Program, kate}}).program); // it has not ended yet
}

TEST_CASE("Older entry chosen in a panel popup")
{
    const auto afterPopup = [](int ms) {
        return around({{1'000, Kind::Program, kate}, {9'000, Kind::Plasma}, {10'000 - ms, Kind::Program, kate}}).program;
    };
    CHECK_FALSE(afterPopup(200));
    CHECK_FALSE(afterPopup(499));
    CHECK(afterPopup(501) == kate);
    CHECK_FALSE(around({{1'000, Kind::Program, kate}, {9'700, Kind::Plasma}, {9'720, Kind::None}, {9'722, Kind::Program, kate}}).program);
}

TEST_CASE("Possible programs around a copy")
{
    const Program third{"third", "Third"};
    // The named program, and one that was active shortly before.
    CHECK(possible(around({{1'000, Kind::Program, kate}})) == std::set<QString>{"org.kde.kate"});
    const FoundProgram named = around({{1'000, Kind::Program, third}, {9'600, Kind::Program, firefox}, {9'900, Kind::Program, kate}});
    CHECK(named.program == kate);
    CHECK(possible(named) == std::set<QString>{"third", "firefox", "org.kde.kate"}); // the first one until 9,600
    CHECK(possible(around({{1'000, Kind::Program, third}, {9'500, Kind::Program, firefox}})) == std::set<QString>{"firefox"});
    // In doubt.
    const FoundProgram doubtful = around({{1'000, Kind::Program, kate}, {9'980, Kind::Plasma}, {9'990, Kind::Program, firefox}, {9'995, Kind::Program, kate}});
    CHECK_FALSE(doubtful.program);
    CHECK(possible(doubtful) == std::set<QString>{"org.kde.kate", "firefox"});
    CHECK(possible(around({{1'000, Kind::Program, kate}, {9'000, Kind::None}})).empty());
    CHECK(possible(around({{1'000, Kind::Program, kate}, {10'002, Kind::Program, firefox}})) == std::set<QString>{"org.kde.kate"});
    // KWin has gone, and has not come back or has.
    CHECK(possible(around({{1'000, Kind::Program, kate}, {9'900, Kind::Lost}})) == std::set<QString>{"org.kde.kate"});
    const FoundProgram back = around({{1'000, Kind::Program, kate}, {9'600, Kind::Lost}, {9'800, Kind::Program, firefox}});
    CHECK(back.program == firefox);
    CHECK(possible(back) == std::set<QString>{"org.kde.kate", "firefox"});
    CHECK_FALSE(around({{1'000, Kind::Program, kate}, {9'960, Kind::Lost}, {9'965, Kind::Program, kate}}).program);
    CHECK_FALSE(around({{1'000, Kind::Program, kate}, {9'000, Kind::Lost}}).program);
}

TEST_CASE("Windows count with the names that they give themselves")
{
    const WindowReport window{.desktopFile = "/usr/share/applications/Org.Example.Vault.desktop", .windowClass = "vault"};
    CHECK(namesOf(window) == QStringList{"Org.Example.Vault", "vault"});
    CHECK(namesOf({.desktopFile = "vault", .windowClass = "Vault"}) == QStringList{"vault"});
    CHECK(namesOf({}).isEmpty());
    ActivePrograms programs;
    programs.add(start, Kind::Nameless, {}, {"vault"});
    programs.add(start + 9'800ms, Kind::Program, kate, {"appimagekit_1-kate", "Org.KDE.Kate"});
    const FoundProgram found = programs.find(start + 10'000ms, start + 10'001ms);
    CHECK(found.program == kate); // the name stays that of the entry
    CHECK(possible(found) == std::set<QString>{"vault", "org.kde.kate", "appimagekit_1-kate"});
    CHECK(possible(programs.find(start + 10'400ms, start + 10'401ms)) == std::set<QString>{"org.kde.kate", "appimagekit_1-kate"});
}

TEST_CASE("Only the reports of the last seconds are kept")
{
    ActivePrograms programs = with({{0, Kind::Program, firefox}, {1'000, Kind::Program, kate}, {2'000, Kind::Program, firefox}});
    CHECK(programs.size() == 3);
    programs.add(start + 17'500ms, Kind::Program, kate);
    CHECK(programs.size() == 2); // the last of the old ones is valid until the new one
    CHECK(programs.find(start + 17'000ms, start + 17'001ms).program == firefox);
}
