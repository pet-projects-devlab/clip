#include "excluded_programs.hpp"
#include "printing.hpp"

using namespace clip;
using namespace clip::app;
using recorder::DesktopEntry;

namespace {

DesktopEntry installed(const QString& id, const QString& name, bool isHidden = false)
{
    return {.id = id, .name = name, .icon = {}, .windowClass = {}, .categories = {}, .isHidden = isHidden};
}

QStringList names(const QList<Choice>& choices)
{
    QStringList result;
    for (const Choice& choice : choices)
        result << choice.exclusion.name;
    return result;
}

} // namespace

TEST_CASE("Ids of the known managers")
{
    // What is packaged under capital letters stands here as it is packaged.
    const QList<std::pair<QString, QStringList>> expected{
        {"KeePassXC", {"org.keepassxc.KeePassXC", "keepassxc", "keepassxc_keepassxc"}},
        {"KeePass", {"keepass2", "keepass"}},
        {"Bitwarden", {"bitwarden", "com.bitwarden.desktop", "com.bitwarden", "bitwarden_bitwarden"}},
        {"1Password", {"com.onepassword.OnePassword", "1password", "1password_1password"}},
        {"Enpass", {"enpass", "io.enpass.Enpass", "enpass_enpass"}},
        {"Proton Pass", {"proton-pass", "me.proton.Pass", "Proton Pass", "proton-pass_proton-pass"}},
        {"GNOME Secrets", {"org.gnome.World.Secrets"}},
    };
    const QList<Exclusion> managers = knownManagers();
    REQUIRE(managers.size() == expected.size());
    QStringList keys;
    for (qsizetype i = 0; i < managers.size(); ++i) {
        const auto& [name, ids] = expected[i];
        INFO(name.toStdString());
        CHECK(managers[i].name == name);
        CHECK(managers[i].isKnown());
        CHECK(managers[i].ids.size() == ids.size());
        for (const QString& id : ids) {
            for (const QString& written : {id, id.toLower(), id.toUpper()}) {
                for (const Exclusion& manager : managers)
                    CHECK(manager.covers(written) == (manager.name == name));
            }
        }
        keys << managers[i].key;
    }
    CHECK(keys == QStringList{"keepassxc", "keepass", "bitwarden", "1password", "enpass", "protonpass", "secrets"});
    CHECK_FALSE(managers.first().covers("org.keepassxc"));
    CHECK_FALSE(managers.first().covers(""));
}

TEST_CASE("Variants of one program are one choice")
{
    const QList<DesktopEntry> programs{
        installed("firefox", "Firefox"),
        installed("firefox_firefox", "firefox"),
        installed("org.gnome.Console", "Terminal"),
        installed("org.mozilla.firefox", "Firefox"),
        installed("xfce4-terminal", "Terminal"),
    };
    SECTION("only installed")
    {
        const QList<Choice> offered = choices({}, programs, {});
        CHECK(names(offered) == QStringList{"Firefox", "Terminal", "Terminal"});
        CHECK(offered[0].exclusion.ids == QStringList{"firefox", "firefox_firefox", "org.mozilla.firefox"});
        CHECK_FALSE(offered[0].exclusion.isKnown());
        CHECK_FALSE(offered[0].isNameShared);
        CHECK(offered[1].exclusion.ids == QStringList{"org.gnome.Console"});
        CHECK(offered[1].isNameShared);
        CHECK(offered[2].exclusion.ids == QStringList{"xfce4-terminal"});
        CHECK(offered[2].isNameShared);
    }
    SECTION("one of them has entries")
    {
        const QList<Choice> offered = choices({{"org.mozilla.Firefox", "Firefox"}, {"xfce4-terminal", "Terminal"}}, programs, {});
        CHECK(names(offered) == QStringList{"Firefox", "Terminal", "Terminal"});
        CHECK(offered[0].isInHistory);
        CHECK(offered[0].exclusion.ids == QStringList{"org.mozilla.Firefox", "firefox", "firefox_firefox"}); // without regard to case
        CHECK(offered[1].isInHistory);
        CHECK(offered[1].isNameShared); // with one under the other heading
        CHECK_FALSE(offered[2].isInHistory);
        CHECK(offered[2].isNameShared);
    }
    SECTION("one was installed after the exclusion")
    {
        const QList<Choice> offered = choices({}, programs, {{.name = "Firefox", .ids = {"FIREFOX", "org.mozilla.firefox"}}});
        CHECK(names(offered) == QStringList{"firefox", "Terminal", "Terminal"});
        CHECK(offered[0].exclusion.ids == QStringList{"firefox_firefox"});
    }
}

TEST_CASE("Programs on offer")
{
    const QList<DesktopEntry> programs{
        installed("com.bitwarden.desktop", "Bitwarden"),
        installed("b", "beta"),
        installed("hidden", "Hidden", true),
        installed("keepassxc", "KeePassXC password manager"),
        installed("nameless", ""),
        installed("org.clip.Clip", "Clip"),
        installed("a", "Alpha"),
    };
    // Those with entries in the order of the history, then the installed ones by name.
    const QList<Program> ofHistory{{"z", "Zeta"}, {"ORG.CLIP.CLIP", "Clip"}, {"hidden", "Hidden"}, {"bitwarden", "bitwarden"}};
    QList<Exclusion> managers = knownManagers();

    QList<Choice> offered = choices(ofHistory, programs, {});
    CHECK(names(offered) == QStringList{"Zeta", "Hidden", "Bitwarden", "Alpha", "beta", "KeePassXC", "nameless"});
    for (const Choice& choice : offered)
        CHECK(choice.isInHistory == QStringList{"Zeta", "Hidden", "Bitwarden"}.contains(choice.exclusion.name));
    CHECK(offered[2].exclusion == managers[2]); // the manager itself with all its ids, once
    CHECK(offered[5].exclusion == managers[0]);

    // What is excluded already is not on offer.
    managers << Exclusion{.name = "Zeta", .ids = {"Z"}};
    offered = choices(ofHistory, programs, managers);
    CHECK(names(offered) == QStringList{"Hidden", "Alpha", "beta", "nameless"});
}
