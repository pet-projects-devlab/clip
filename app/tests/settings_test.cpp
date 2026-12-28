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
