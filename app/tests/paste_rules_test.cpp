#include "history_fixture.hpp" // readable values
#include "paste_rules.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

using namespace clip;
using namespace clip::app;

namespace {

recorder::DesktopEntries installed()
{
    const QTemporaryDir folder;
    const auto add = [&](const QString& id, const QByteArray& lines) {
        QFile file(folder.filePath(id + ".desktop"));
        REQUIRE(file.open(QIODevice::WriteOnly));
        file.write("[Desktop Entry]\nType=Application\n" + lines);
    };
    add("org.kde.kate", "Name=Kate\nCategories=Qt;KDE;Utility;\n");
    add("org.kde.konsole", "Name=Konsole\nCategories=Qt;KDE;System;TerminalEmulator;\n");
    add("org.gnome.Ptyxis", "Name=Terminal\nCategories=GNOME;TerminalEmulator;\n");
    add("debian-xterm", "Name=XTerm\nStartupWMClass=XTerm\nCategories=System;TerminalEmulator;\n");
    add("org.kde.plasmashell", "Name=Plasma\nNoDisplay=true\n");
    add("helper", "Name=Helper\nNoDisplay=true\n");
    add("org.example.long", "Name=A program with a name of more than thirty letters\n");
    add("org.example.odd", "Name=Black & <White>\\nnew\n");
    return recorder::DesktopEntries::read({folder.path()}, {"en"});
}

} // namespace

TEST_CASE("Rules for windows")
{
    using Kind = PasteRule::Kind;
    const recorder::DesktopEntries entries = installed();
    struct Case { QString program, windowClass; bool isSkipped; Kind kind; PasteKeys keys = PasteKeys::CtrlV; };
    for (const Case& c : {
             Case{"org.kde.kate", "kate", false, Kind::Paste},
             Case{"org.kde.kate.desktop", "", false, Kind::Paste},
             Case{"", "Unheard Of", false, Kind::Paste},
             Case{"unheard.of", "", false, Kind::Paste},
             // Refused by name
             Case{"org.clip.Clip", "", false, Kind::Refused},
             Case{"", "clip", false, Kind::Refused},
             Case{"plasmashell", "", false, Kind::Refused},
             Case{"org.kde.plasmashell", "", false, Kind::Refused},
             Case{"krunner", "", false, Kind::Refused},
             Case{"org.kde.krunner", "", false, Kind::Refused},
             Case{"kscreenlocker_greet", "", false, Kind::Refused},
             Case{"ksmserver-logout-greeter", "", false, Kind::Refused},
             Case{"ksplashqml", "", false, Kind::Refused},
             Case{"polkit-kde-authentication-agent-1", "", false, Kind::Refused},
             Case{"org.kde.polkit-kde-authentication-agent-1.desktop", "", false, Kind::Refused},
             Case{"kwalletd6", "", false, Kind::Refused},
             Case{"org.kde.kwalletd6", "", false, Kind::Refused},
             Case{"ksshaskpass", "", false, Kind::Refused},
             Case{"org.kde.ksshaskpass", "", false, Kind::Refused},
             Case{"", "Pinentry-qt", false, Kind::Refused},
             Case{"", "lxqt-policykit-agent", false, Kind::Refused},
             Case{"", "Polkit-gnome-authentication-agent-1", false, Kind::Refused},
             Case{"gcr-prompter", "", false, Kind::Refused},
             Case{"", "gcr4-ssh-askpass", false, Kind::Refused},
             Case{"gcr-ssh-askpass", "", false, Kind::Refused},
             Case{"", "ssh-askpass", false, Kind::Refused},
             Case{"seahorse-ssh-askpass", "", false, Kind::Refused},
             Case{"org.gnome.seahorse.ssh-askpass", "", false, Kind::Refused},
             Case{"org.gnome.Shell", "", false, Kind::Refused},
             Case{"", "org.gnome.Shell.Screencast", false, Kind::Refused},
             Case{"gdm", "", false, Kind::Refused},
             Case{"org.gnome.Shell.Extensions", "", false, Kind::Paste}, // a program for the user
             Case{"org.gnome.seahorse.Application", "", false, Kind::Paste},
             // Only the whole name counts there
             Case{"clipboard-tool", "", false, Kind::Paste},
             Case{"krunner-editor", "", false, Kind::Paste},
             // Hidden from the taskbar, or unknown altogether
             Case{"unheard.of", "", true, Kind::Refused},
             Case{"helper", "", true, Kind::Refused},
             Case{"helper", "", false, Kind::Paste},
             Case{"org.kde.kate", "", true, Kind::Paste},
             Case{"", "", false, Kind::Refused},
             // No keys of their own
             Case{"", "XTerm", false, Kind::CopyOnly},
             Case{"debian-xterm", "", false, Kind::CopyOnly},
             Case{"debian-uxterm", "", false, Kind::CopyOnly},
             Case{"", "UXTerm", false, Kind::CopyOnly},
             Case{"", "URxvt", false, Kind::CopyOnly},
             Case{"rxvt", "", false, Kind::CopyOnly},
             Case{"rxvt-unicode", "", false, Kind::CopyOnly},
             Case{"", "st", false, Kind::CopyOnly},
             Case{"", "st-256color", false, Kind::CopyOnly},
             // Terminals, by category and by name
             Case{"org.kde.konsole", "konsole", false, Kind::PasteTerminal, PasteKeys::CtrlShiftV},
             Case{"", "konsole", false, Kind::PasteTerminal, PasteKeys::CtrlShiftV},
             Case{"kitty", "", false, Kind::PasteTerminal, PasteKeys::CtrlShiftV},
             Case{"", "Alacritty", false, Kind::PasteTerminal, PasteKeys::CtrlShiftV},
             Case{"foot", "", false, Kind::PasteTerminal, PasteKeys::CtrlShiftV},
             Case{"wezterm", "", false, Kind::PasteTerminal, PasteKeys::CtrlShiftV},
             Case{"org.wezfurlong.wezterm", "", false, Kind::PasteTerminal, PasteKeys::CtrlShiftV},
             Case{"", "gnome-terminal-server", false, Kind::PasteTerminal, PasteKeys::CtrlShiftV},
             Case{"org.gnome.Terminal", "", false, Kind::PasteTerminal, PasteKeys::CtrlShiftV},
             Case{"org.gnome.Ptyxis", "", false, Kind::PasteTerminal, PasteKeys::CtrlShiftInsert},
             Case{"ptyxis", "", false, Kind::PasteTerminal, PasteKeys::CtrlShiftInsert},
             Case{"org.gnome.Console", "", false, Kind::PasteTerminal, PasteKeys::CtrlShiftInsert},
             Case{"kgx", "", false, Kind::PasteTerminal, PasteKeys::CtrlShiftInsert},
             // The first row that matches counts
             Case{"org.kde.kate", "pinentry", false, Kind::Refused},
             Case{"org.kde.konsole", "xterm", false, Kind::CopyOnly},
             Case{"", "XTerm", true, Kind::CopyOnly}, // it has a visible entry
             Case{"kitty", "", true, Kind::Refused}}) {
        INFO(c.program.toStdString() << " / " << c.windowClass.toStdString() << (c.isSkipped ? ", not in the taskbar" : ""));
        const PasteRule rule = ruleFor(c.program, c.windowClass, c.isSkipped, entries);
        CHECK(rule.kind == c.kind);
        CHECK(rule.keys == c.keys);
    }

    const auto name = [&](const QString& program, const QString& windowClass = {}) { return ruleFor(program, windowClass, false, entries).name; };
    CHECK(name("org.kde.kate") == u"Kate");
    CHECK(name("unheard.of") == u"unheard.of");
    CHECK(name("", "Unheard Of") == u"Unheard Of");
    CHECK(name("org.example.odd") == u"Black & <White> new");
    CHECK(name("org.example.long") == u"A program with a name of more…");
    CHECK(name("", QString(28, u'a') + QStringLiteral(u"\U0001F600") + "bcd") == QString(28, u'a') + QStringLiteral(u"…")); // not half a letter
}
