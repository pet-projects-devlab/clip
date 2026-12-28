#include "printing.hpp"
#include "settings.hpp"

#include <QSignalSpy>
#include <QTemporaryDir>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

class SettingsFile {
public:
    QString folder() const { return m_temporary.path() + "/config/clip"; }
    QString path() const { return folder() + "/clip.conf"; }
    void write(const QByteArray& bytes) const
    {
        REQUIRE(QDir().mkpath(folder()));
        QFile file(path());
        REQUIRE(file.open(QIODevice::WriteOnly));
        REQUIRE(file.write(bytes) == bytes.size());
    }
    QStringList names() const { return QDir(folder()).entryList(QDir::Files | QDir::Hidden, QDir::Name); }

private:
    QTemporaryDir m_temporary;
};

QStringList namesOf(const QList<Exclusion>& exclusions)
{
    QStringList names;
    for (const Exclusion& exclusion : exclusions)
        names << exclusion.name;
    return names;
}

const QStringList sevenManagers{"KeePassXC", "KeePass", "Bitwarden", "1Password", "Enpass", "Proton Pass", "GNOME Secrets"};

const KeepRules someRules{.days = 30, .pictureDays = 7, .entries = 1'000, .bytes = 500'000'000};

} // namespace

TEST_CASE("First start without a file")
{
    const SettingsFile file;
    Settings settings(file.path());
    CHECK((settings.keepRules() == KeepRules{}));
    CHECK(settings.sizeTold() == 0);
    CHECK_FALSE(settings.damagedFile());
    CHECK_FALSE(settings.isSaveFailing());
    CHECK_FALSE(QFileInfo::exists(file.folder()));

    settings.setKeepRules(someRules);
    settings.setSizeTold(2'000'000'000);
    CHECK(modeOf(file.folder()) == 0700);
    CHECK(modeOf(file.path()) == 0600);
    CHECK(file.names() == QStringList{"clip.conf"});
    const Settings again(file.path());
    CHECK((again.keepRules() == someRules));
    CHECK(again.sizeTold() == 2'000'000'000);
}

TEST_CASE("Unknown settings stay")
{
    const SettingsFile file;
    file.write("[history]\nkeepDays=90\nshape=round\n\n[hotkeys]\nquick=Ctrl+Alt+V\n\n[future]\nlist=a, b\n");
    Settings settings(file.path());
    CHECK((settings.keepRules() == KeepRules{.days = 90}));

    settings.setKeepRules({.entries = 1'000});

    const QByteArray bytes = bytesOf(file.path());
    for (const char* line : {"shape=round", "[hotkeys]\nquick=Ctrl+Alt+V", "[future]\nlist=a, b", "maxEntries=1000"})
        CHECK(bytes.contains(line));
    CHECK_FALSE(bytes.contains("keepDays"));
}

TEST_CASE("Value that cannot be used")
{
    for (const QByteArray value : {"soon", "-5", "0", "99999999999999999999999", "36501000000", "1.5", ""}) {
        CAPTURE(value);
        const SettingsFile file;
        file.write("[history]\nkeepDays=" + value + "\nkeepPicturesDays=" + value + "\nmaxEntries=" + value
                   + "\nmaxMegabytes=" + value + "\nsizeToldMegabytes=" + value + "\n");
        const Settings settings(file.path());
        CHECK((settings.keepRules() == KeepRules{}));
        CHECK(settings.sizeTold() == 0);
        CHECK_FALSE(settings.damagedFile());
    }
}

TEST_CASE("Damaged settings file is put aside")
{
    for (const QByteArray& bytes : {QByteArray(300, '\0'), QByteArray("%PDF-1.7 something else\nand more")}) {
        const SettingsFile file;
        QStringList kept;
        for (int time = 0; time < 2; ++time) { // the second name is taken already
            file.write(bytes);
            Settings settings(file.path());
            REQUIRE(settings.damagedFile());
            kept << *settings.damagedFile();
            CHECK(QFileInfo(kept.last()).path() == file.folder());
            CHECK((bytesOf(kept.last()) == bytes));
            CHECK((settings.keepRules() == KeepRules{}));
            settings.setKeepRules(someRules);
            CHECK((Settings(file.path()).keepRules() == someRules));
        }
        CHECK(kept.removeDuplicates() == 0);
    }
}

TEST_CASE("Writing the settings fails and works again")
{
    const SettingsFile file;
    file.write("[history]\nkeepDays=90\n");
    Settings settings(file.path());
    QSignalSpy failed(&settings, &Settings::saveFailed);
    setMode(file.path(), 0400);
    setMode(file.folder(), 0500);
    settings.setKeepRules({.days = 30});
    CHECK((settings.keepRules() == KeepRules{.days = 30}));
    CHECK(settings.isSaveFailing());
    REQUIRE(failed.size() == 1);

    setMode(file.folder(), 0700);
    setMode(file.path(), 0600);
    settings.setKeepRules({.days = 30, .entries = 1'000});
    CHECK_FALSE(settings.isSaveFailing());
    CHECK(failed.size() == 2);
    CHECK((Settings(file.path()).keepRules() == KeepRules{.days = 30, .entries = 1'000}));
}

TEST_CASE("Unknown appearance value")
{
    const SettingsFile file;
    file.write("[appearance]\ntheme=purple\nquickEntries=7\ntextSize=\ndensity=compact\n");
    const auto keepsUnknown = [&] {
        const QByteArray bytes = bytesOf(file.path());
        return bytes.contains("theme=purple") && bytes.contains("quickEntries=7") && bytes.contains("textSize=\n");
    };
    Settings settings(file.path());
    QSignalSpy failed(&settings, &Settings::saveFailed), changed(&settings, &Settings::changed);
    Appearance expected{.density = Density::Compact};
    CHECK((settings.appearance() == expected));
    CHECK_FALSE(settings.damagedFile());

    expected.language = LanguageChoice::English;
    settings.setAppearance(expected);
    CHECK((settings.appearance() == expected));
    CHECK(changed.size() == 1);
    settings.setAppearance(expected);
    CHECK(changed.size() == 1);
    CHECK(bytesOf(file.path()).contains("language=en"));
    CHECK(keepsUnknown());
    CHECK((Settings(file.path()).appearance() == expected));

    settings.setKeepRules(someRules);
    CHECK(keepsUnknown());

    // What could not be written comes with the next writing, and nothing else.
    setMode(file.path(), 0400);
    setMode(file.folder(), 0500);
    expected.hasPreview = false;
    settings.setAppearance(expected);
    CHECK(settings.isSaveFailing());
    CHECK((settings.appearance() == expected));
    setMode(file.folder(), 0700);
    setMode(file.path(), 0600);
    settings.setKeepRules({});
    CHECK(failed.size() == 2);
    CHECK((Settings(file.path()).appearance() == expected));
    CHECK(keepsUnknown());

    // Every value by its word, also when it is the default again.
    const Appearance all{.theme = Theme::Dark, .language = LanguageChoice::Russian, .textSize = TextSize::Large,
                         .density = Density::Spacious, .quickEntries = 100, .hasRowDetails = false, .hasPreview = true};
    settings.setAppearance(all);
    CHECK((Settings(file.path()).appearance() == all));
    const QByteArray bytes = bytesOf(file.path());
    for (const char* line : {"theme=dark", "language=ru", "textSize=large", "density=spacious", "quickEntries=100", "rowDetails=false", "preview=true"})
        CHECK(bytes.contains(line));
    settings.setAppearance({});
    CHECK((Settings(file.path()).appearance() == Appearance{}));
}

TEST_CASE("Appearance reaches the next process")
{
    // As with the general choices below: read under another name, because Qt remembers the file.
    const Appearance chosen{.theme = Theme::Dark, .language = LanguageChoice::English, .textSize = TextSize::Small,
                            .density = Density::Compact, .quickEntries = 64, .hasRowDetails = false, .hasPreview = false};
    const SettingsFile written, read;
    Settings settings(written.path());
    settings.setAppearance(chosen);
    read.write(bytesOf(written.path()));
    CHECK((Settings(read.path()).appearance() == chosen));

    // Also when the file was removed meanwhile.
    Settings again(read.path());
    REQUIRE(QFile::remove(read.path()));
    again.setKeepRules({.days = 30});
    const SettingsFile last;
    last.write(bytesOf(read.path()));
    CHECK((Settings(last.path()).appearance() == chosen));
}

TEST_CASE("Unknown general values")
{
    const QByteArray unknown = "[program]\ntrayIcon=sometimes\nchoice=ask\nformatting=a, b\ncolour=red\n";
    const SettingsFile file;
    file.write(unknown);
    {
        Settings settings(file.path());
        CHECK((settings.general() == General{}));
        settings.setKeepRules({.days = 90});
        for (const char* line : {"trayIcon=sometimes", "choice=ask", "formatting=a, b", "colour=red", "keepDays=90"})
            CHECK(bytesOf(file.path()).contains(line));
        QSignalSpy changed(&settings, &Settings::changed);
        settings.setGeneral({});
        CHECK(changed.isEmpty());
        settings.setGeneral({.choosing = {.pastes = false}});
        CHECK(changed.size() == 1);
    }
    const QByteArray bytes = bytesOf(file.path());
    for (const char* line : {"trayIcon=sometimes", "choice=copy", "formatting=a, b", "colour=red"})
        CHECK(bytes.contains(line));
    Settings again(file.path());
    CHECK((again.general() == General{.choosing = {.pastes = false}}));

    // The default is written too, once the user has chosen it.
    again.setGeneral({.hasTray = false, .choosing = {.pastes = true, .isPlain = true}});
    again.setGeneral({.hasTray = true, .choosing = {.pastes = true, .isPlain = true}});
    for (const char* line : {"trayIcon=true", "choice=paste", "formatting=leave"})
        CHECK(bytesOf(file.path()).contains(line));
    CHECK((Settings(file.path()).general() == General{.choosing = {.isPlain = true}}));
}

TEST_CASE("General choices reach the next process")
{
    // Qt gives another object for the same path what it has in memory, so the file is read under another name.
    const SettingsFile written, read;
    const General chosen{.hasTray = false, .choosing = {.pastes = false, .isPlain = true}};
    Settings(written.path()).setGeneral(chosen);
    read.write(bytesOf(written.path()));
    CHECK((Settings(read.path()).general() == chosen));
}

TEST_CASE("General choices outlast a file that is removed")
{
    const SettingsFile file;
    file.write("[program]\ntrayIcon=false\nchoice=copy\n");
    Settings settings(file.path());
    REQUIRE(QFile::remove(file.path()));
    settings.setKeepRules({.days = 30});
    for (const char* line : {"trayIcon=false", "choice=copy"})
        CHECK(bytesOf(file.path()).contains(line));
}

TEST_CASE("Choice whose writing failed is written with the next one")
{
    const SettingsFile file;
    file.write("[program]\nformatting=ask\n");
    Settings settings(file.path());
    setMode(file.path(), 0400);
    setMode(file.folder(), 0500);
    settings.setGeneral({.hasTray = false});
    CHECK(settings.isSaveFailing());
    CHECK((settings.general() == General{.hasTray = false}));
    setMode(file.folder(), 0700);
    setMode(file.path(), 0600);

    settings.setKeepRules({.days = 30});

    CHECK_FALSE(settings.isSaveFailing());
    CHECK((Settings(file.path()).general() == General{.hasTray = false}));
    CHECK(bytesOf(file.path()).contains("formatting=ask"));
}

TEST_CASE("Removed manager stays removed")
{
    const SettingsFile file;
    const Exclusion own{.name = "My, program", .ids = {"org.example.Mine", "mine"}}, bitwarden = knownManagers()[2], enpass = knownManagers()[4];
    QStringList expected = sevenManagers;
    {
        Settings settings(file.path());
        CHECK(namesOf(settings.exclusions()) == expected);
        QSignalSpy changed(&settings, &Settings::changed);
        settings.exclude(own);
        settings.include(bitwarden);
        CHECK(changed.size() == 2);
        settings.exclude(own); // nothing new
        settings.include(bitwarden);
        CHECK(changed.size() == 2);
    }
    expected.removeOne("Bitwarden");
    {
        Settings settings(file.path());
        CHECK(namesOf(settings.exclusions()) == expected + QStringList{own.name});
        CHECK(settings.exclusions().last() == own);
        CHECK_FALSE(isExcluded(settings.exclusions(), "com.bitwarden.desktop"));
        settings.include(enpass);
        settings.exclude(enpass); // "Вернуть"
    }
    {
        Settings settings(file.path());
        CHECK(namesOf(settings.exclusions()) == expected + QStringList{own.name});
        CHECK(isExcluded(settings.exclusions(), "ENPASS"));
        settings.include(own);
        CHECK(namesOf(settings.exclusions()) == expected);
    }
    CHECK(namesOf(Settings(file.path()).exclusions()) == expected);
    CHECK_FALSE(bytesOf(file.path()).contains("Mine"));

    // Two that share an id: it stays excluded as long as one of them is there.
    Settings settings(file.path());
    const Exclusion overlapping{.name = "Other", .ids = {"MINE", "other"}};
    settings.exclude(own);
    settings.exclude(overlapping);
    settings.include(own);
    CHECK(isExcluded(settings.exclusions(), "mine"));
    CHECK_FALSE(isExcluded(settings.exclusions(), "org.example.Mine"));
}

TEST_CASE("Broken item in the list")
{
    const SettingsFile file;
    file.write("[privacy]\nremovedManagers=future, enpass\n"
               "programs\\1\\name=Without an id\n"
               "programs\\2\\name=Mine\nprograms\\2\\ids=org.example.Mine, , mine\n"
               "programs\\3\\name=Too long\nprograms\\3\\ids=" + QByteArray(201, 'x') + "\n"
               "programs\\4\\ids=without.a.name\n"
               "programs\\size=5\n");
    Settings settings(file.path());
    CHECK_FALSE(settings.damagedFile());
    QStringList expected = sevenManagers;
    expected.removeOne("Enpass");
    CHECK(namesOf(settings.exclusions()) == expected + QStringList{"Mine", "without.a.name"});
    CHECK(settings.exclusions()[6].ids == QStringList{"org.example.Mine", "mine"});

    // A manager that only a later version knows is still removed there.
    settings.exclude(knownManagers()[4]);
    CHECK(bytesOf(file.path()).contains("removedManagers=future\n"));
    CHECK(namesOf(Settings(file.path()).exclusions()) == sevenManagers + QStringList{"Mine", "without.a.name"});

    // Not more than can have been made by hand.
    QByteArray many = "[privacy]\n";
    for (int i = 1; i <= 600; ++i)
        many += "programs\\" + QByteArray::number(i) + "\\ids=id" + QByteArray::number(i) + '\n';
    file.write(many + "programs\\size=2000000000\n");
    CHECK(Settings(file.path()).exclusions().size() == 507);
}

TEST_CASE("Unusable limit for a copy")
{
    constexpr qint64 megabyte = 1024 * 1024;
    const SettingsFile file;
    CHECK(Settings(file.path()).maxCopyBytes() == 64 * megabyte);
    for (const QByteArray value : {"0", "65", "much", "-5", "1.5", ""}) {
        CAPTURE(value);
        file.write("[history]\nmaxCopyMegabytes=" + value + "\n");
        CHECK(Settings(file.path()).maxCopyBytes() == 64 * megabyte);
    }
    file.write("[history]\nmaxCopyMegabytes=33\n"); // not on offer, but possible
    Settings settings(file.path());
    CHECK(settings.maxCopyBytes() == 33 * megabyte);
    QSignalSpy changed(&settings, &Settings::changed);
    settings.setMaxCopyBytes(5 * megabyte);
    settings.setMaxCopyBytes(5 * megabyte);
    CHECK(changed.size() == 1);
    CHECK(Settings(file.path()).maxCopyBytes() == 5 * megabyte);
}
