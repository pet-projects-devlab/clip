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
