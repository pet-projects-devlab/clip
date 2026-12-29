#include "service_fixture.hpp"

#include <QDir>
#include <QDirIterator>
#include <QImage>
#include <QProcess>

using namespace clip::test;

namespace {

QStringList everythingIn(const QString& folder)
{
    QStringList found;
    QDirIterator all(folder, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (all.hasNext())
        found << all.next();
    return found;
}

} // namespace

TEST_CASE("Sample data stays in its own folder")
{
    const QTemporaryDir home, temporary, pictures, cache;
    QProcess sample;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    for (const char* name : {"XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_STATE_HOME"})
        environment.insert(name, home.path());
    environment.insert("HOME", home.path());
    environment.insert("XDG_CACHE_HOME", cache.path()); // for the system's font library
    environment.insert("TMPDIR", temporary.path());
    sample.setProcessEnvironment(environment);
    sample.setProcessChannelMode(QProcess::ForwardedChannels);
    sample.start(CLIP_SAMPLE, {"--screenshots", pictures.path()});
    REQUIRE(sample.waitForStarted());
    bool wasUsed = false;
    REQUIRE(eventually([&] {
        wasUsed = wasUsed || !everythingIn(temporary.path()).filter("history.db").isEmpty();
        return sample.state() == QProcess::NotRunning;
    }, 180'000)); // about a minute on an idle computer
    CHECK(sample.exitCode() == 0);
    CHECK(wasUsed);
    CHECK(everythingIn(home.path()).isEmpty());
    CHECK(everythingIn(temporary.path()).isEmpty());

    const QStringList names = QDir(pictures.path()).entryList({"*.png"});
    CHECK(names.size() == 166);
    for (const QString& name : names) {
        INFO(name.toStdString());
        const bool isPart = name.startsWith("question-") || name.startsWith("choices-");
        CHECK(QImage(pictures.path() + '/' + name).width() >= (isPart ? 100 : name.startsWith("help-smallest") || name.startsWith("help-part-") ? 700 : name.startsWith("settings-") || name.startsWith("help-") ? 1'000 : 1'150));
    }
}
