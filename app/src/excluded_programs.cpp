#include "excluded_programs.hpp"

#include <algorithm>

namespace clip::app {

namespace {

const QString clipItself = QStringLiteral("org.clip.Clip");

bool isSame(const QString& one, const QString& other)
{
    return one.compare(other, Qt::CaseInsensitive) == 0;
}

// "firefox" of "org.mozilla.firefox" and of "firefox_firefox".
QString lastPart(const QString& id)
{
    return id.sliced(std::max(id.lastIndexOf(u'.'), id.lastIndexOf(u'_')) + 1);
}

const Exclusion* coveringOne(const QList<Exclusion>& exclusions, const QString& id)
{
    const auto found = std::ranges::find_if(exclusions, [&](const Exclusion& exclusion) { return exclusion.covers(id); });
    return found == exclusions.end() ? nullptr : &*found;
}

} // namespace

const QList<Exclusion>& knownManagers()
{
    // Those of the form <a>_<b> are snaps.
    // "com.bitwarden" is what is left of the id before it where the ending ".desktop" is taken for that of a file.
    static const QList<Exclusion> managers{
        {QStringLiteral("KeePassXC"), {QStringLiteral("org.keepassxc.keepassxc"), QStringLiteral("keepassxc"), QStringLiteral("keepassxc_keepassxc")}, QStringLiteral("keepassxc")},
        {QStringLiteral("KeePass"), {QStringLiteral("keepass2"), QStringLiteral("keepass")}, QStringLiteral("keepass")},
        {QStringLiteral("Bitwarden"), {QStringLiteral("bitwarden"), QStringLiteral("com.bitwarden.desktop"), QStringLiteral("com.bitwarden"), QStringLiteral("bitwarden_bitwarden")}, QStringLiteral("bitwarden")},
        {QStringLiteral("1Password"), {QStringLiteral("com.onepassword.onepassword"), QStringLiteral("1password"), QStringLiteral("1password_1password")}, QStringLiteral("1password")},
        {QStringLiteral("Enpass"), {QStringLiteral("enpass"), QStringLiteral("io.enpass.enpass"), QStringLiteral("enpass_enpass")}, QStringLiteral("enpass")},
        {QStringLiteral("Proton Pass"), {QStringLiteral("proton-pass"), QStringLiteral("me.proton.pass"), QStringLiteral("proton pass"), QStringLiteral("proton-pass_proton-pass")}, QStringLiteral("protonpass")},
        {QStringLiteral("GNOME Secrets"), {QStringLiteral("org.gnome.world.secrets")}, QStringLiteral("secrets")},
    };
    return managers;
}

bool isExcluded(const QList<Exclusion>& exclusions, const QString& id)
{
    return coveringOne(exclusions, id) != nullptr;
}

QList<Choice> choices(const QList<Program>& ofHistory, const QList<recorder::DesktopEntry>& installed, const QList<Exclusion>& excluded)
{
    QList<Choice> result;
    const auto add = [&](const QString& id, const QString& name, bool isInHistory) {
        if (id.isEmpty() || isSame(id, clipItself) || isExcluded(excluded, id))
            return;
        const Exclusion* const manager = coveringOne(knownManagers(), id);
        const auto same = std::ranges::find_if(result, [&](const Choice& choice) {
            if (manager || choice.exclusion.isKnown())
                return manager && choice.exclusion == *manager;
            return isSame(choice.exclusion.name, name) && isSame(lastPart(choice.exclusion.ids.first()), lastPart(id));
        });
        if (same == result.end())
            result << Choice{.exclusion = manager ? *manager : Exclusion{.name = name, .ids = {id}}, .isInHistory = isInHistory};
        else if (!same->exclusion.covers(id))
            same->exclusion.ids << id;
    };
    for (const Program& program : ofHistory)
        add(program.id, program.name, true);
    const qsizetype inHistory = result.size();
    for (const recorder::DesktopEntry& entry : installed) {
        if (!entry.isHidden)
            add(entry.id, entry.name.isEmpty() ? recorder::cleanedName(entry.id) : entry.name, false);
    }

    std::stable_sort(result.begin() + inHistory, result.end(), [](const Choice& one, const Choice& other) {
        return one.exclusion.name.toLower().localeAwareCompare(other.exclusion.name.toLower()) < 0;
    });
    QHash<QString, int> names;
    for (const Choice& choice : std::as_const(result))
        ++names[choice.exclusion.name.toLower()];
    for (Choice& choice : result)
        choice.isNameShared = names.value(choice.exclusion.name.toLower()) > 1;
    return result;
}

} // namespace clip::app
