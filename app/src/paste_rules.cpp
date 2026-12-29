#include "paste_rules.hpp"

#include <algorithm>
#include <array>

namespace clip::app {

namespace {

constexpr qsizetype maxShownName = 30;

constexpr std::array refused{u"org.clip.clip", u"clip", u"plasmashell", u"org.kde.plasmashell", u"krunner", u"org.kde.krunner"};
constexpr std::array refusedBeginnings{u"kscreenlocker", u"ksmserver", u"ksplash", u"polkit-kde-authentication-agent",
                                       u"org.kde.polkit-kde-authentication-agent", u"kwalletd", u"org.kde.kwalletd", u"ksshaskpass",
                                       u"org.kde.ksshaskpass", u"pinentry", u"lxqt-policykit", u"polkit-gnome", u"gcr-prompter", u"gcr4-ssh-askpass",
                                       u"gcr-ssh-askpass", u"ssh-askpass", u"seahorse-ssh-askpass", u"org.gnome.seahorse.ssh-askpass",
                                       u"org.gnome.shell", u"gdm"};
constexpr QStringView notRefused = u"org.gnome.shell.extensions"; // a program for the user
constexpr std::array copyOnly{u"xterm", u"uxterm", u"debian-xterm", u"debian-uxterm", u"urxvt", u"rxvt", u"rxvt-unicode", u"st", u"st-256color"};
// In these Ctrl+Shift+V does nothing while a layout like the Russian one is active.
constexpr std::array insertTerminals{u"org.gnome.ptyxis", u"ptyxis", u"org.gnome.console", u"kgx"};
constexpr std::array terminals{u"kitty", u"alacritty", u"foot", u"wezterm", u"org.wezfurlong.wezterm", u"konsole", u"org.kde.konsole",
                                u"gnome-terminal-server", u"org.gnome.terminal"};

QString comparable(const QString& name)
{
    constexpr QStringView ending = u".desktop";
    const QString small = name.trimmed().toLower();
    return small.endsWith(ending) ? small.chopped(ending.size()) : small;
}

QString shown(QString name)
{
    if (name.size() <= maxShownName)
        return name;
    name.truncate(name[maxShownName - 2].isHighSurrogate() ? maxShownName - 2 : maxShownName - 1);
    return name + u'…';
}

} // namespace

PasteRule ruleFor(const QString& program, const QString& windowClass, bool isSkippedByTaskbar, const recorder::DesktopEntries& entries)
{
    using Kind = PasteRule::Kind;
    const QString id = comparable(program), otherId = comparable(windowClass);
    const auto isOneOf = [&](const auto& names) {
        return std::ranges::any_of(names, [&](QStringView name) { return id == name || otherId == name; });
    };
    const auto beginsLikeOneOf = [&](const auto& names) {
        return std::ranges::any_of(names, [&](QStringView name) { return (id.startsWith(name) && id != notRefused) || (otherId.startsWith(name) && otherId != notRefused); });
    };
    const recorder::DesktopEntry* entry = entries.find(program, windowClass);
    PasteRule rule;
    if (const auto known = entries.programFor(program, windowClass))
        rule.name = shown(known->name);

    if ((id.isEmpty() && otherId.isEmpty()) || isOneOf(refused) || beginsLikeOneOf(refusedBeginnings)
        || (isSkippedByTaskbar && (!entry || entry->isHidden))) {
        rule.kind = Kind::Refused;
    } else if (isOneOf(copyOnly)) {
        rule.kind = Kind::CopyOnly;
    } else if (isOneOf(insertTerminals)) {
        rule.kind = Kind::PasteTerminal;
        rule.keys = PasteKeys::CtrlShiftInsert;
    } else if (isOneOf(terminals) || (entry && entry->categories.contains(QStringLiteral("TerminalEmulator")))) {
        rule.kind = Kind::PasteTerminal;
        rule.keys = PasteKeys::CtrlShiftV;
    } else {
        rule.kind = Kind::Paste;
    }
    return rule;
}

} // namespace clip::app
