#include "../../recorder/tests/eventually.hpp"
#include "helpers.hpp"
#include "program_files.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QDir>
#include <QTemporaryDir>

#include <unistd.h>

using namespace clip;
using namespace clip::app;

namespace {

constexpr qint64 second = 1'000;

// A made-up installation, watched with a clock of its own. A look happens every 30 s, as in the program.
class Watched {
public:
    enum Kind { Installed, BuildFolder };

    explicit Watched(Kind kind = Installed)
    {
        paths.program = m_folder.filePath("clip");
        paths.recorder = m_folder.filePath("clip-recorder");
        if (kind == Installed)
            paths.desktopEntry = m_folder.filePath("clip.desktop");
        paths.running = m_folder.filePath("running"); // the same file, which stays when that of clip goes
        for (const QString& path : {paths.program, paths.recorder})
            install(path);
        if (kind == Installed)
            install(paths.desktopEntry);
        REQUIRE(::link(QFile::encodeName(paths.program), QFile::encodeName(paths.running)) == 0);
    }

    void watch()
    {
        ProgramFiles::Times times;
        times.now = [this] { return m_now; };
        files = std::make_unique<ProgramFiles>(paths, times);
    }
    // As a package manager does it: the new file is renamed over the old one.
    void install(const QString& path)
    {
        QFile file(m_folder.filePath("new"));
        REQUIRE(file.open(QIODevice::WriteOnly));
        file.write("program");
        file.close();
        REQUIRE(::rename(QFile::encodeName(file.fileName()), QFile::encodeName(path)) == 0);
    }
    void remove(const QString& path) { REQUIRE(QFile::remove(path)); }
    void wait(qint64 ms)
    {
        for (const qint64 end = m_now + ms; m_now < end;) {
            m_now += 30 * second;
            files->look();
        }
    }
    // Without a look, as when the computer sleeps or the clock is set back.
    void jump(qint64 ms) { m_now += ms; }

    ProgramFiles::Paths paths;
    std::unique_ptr<ProgramFiles> files;

private:
    QTemporaryDir m_folder;
    qint64 m_now = 1'000 * second;
};

} // namespace

TEST_CASE("Files are still changing")
{
    Watched test;
    test.watch();
    int changes = 0;
    QObject::connect(test.files.get(), &ProgramFiles::changed, test.files.get(), [&] { ++changes; });
    test.wait(600 * second);
    CHECK_FALSE(test.files->isReplaced());
    CHECK(changes == 0);

    test.install(test.paths.program); // the same version once more counts as well
    test.wait(30 * second);
    CHECK(test.files->isReplaced());
    CHECK(changes == 1);

    SECTION("40 seconds later the other file comes")
    {
        test.jump(10 * second);
        test.install(test.paths.recorder);
        test.wait(60 * second);
        CHECK_FALSE(test.files->isSettled());
        test.wait(30 * second);
        CHECK(test.files->isSettled());
        CHECK(changes == 2);
        test.install(test.paths.program); // the next update
        test.wait(30 * second);
        CHECK_FALSE(test.files->isSettled());
    }
    SECTION("A file is missing meanwhile")
    {
        test.remove(test.paths.recorder);
        test.wait(300 * second);
        CHECK_FALSE(test.files->isSettled());
    }
    SECTION("The computer sleeps for hours, or its clock is set back")
    {
        test.jump(GENERATE(5 * 3'600 * second, -600 * second));
        test.files->look();
        CHECK_FALSE(test.files->isSettled());
        test.wait(60 * second);
        CHECK(test.files->isSettled());
    }
}

TEST_CASE("Start in the middle of an update")
{
    Watched test;
    test.install(test.paths.program);
    test.watch();
    CHECK(test.files->isReplaced());
    test.wait(60 * second);
    CHECK(test.files->isSettled());
}

TEST_CASE("Files settle without waiting for the next look")
{
    Watched test;
    ProgramFiles::Times times;
    times.lookMs = 60'000;
    times.settleMs = 300;
    ProgramFiles files(test.paths, times);
    test.install(test.paths.program);
    files.look();
    CHECK_FALSE(files.isSettled());
    CHECK(clip::test::eventually([&] { return files.isSettled(); }, 2'000));
}

TEST_CASE("One file is missing for long")
{
    Watched test;
    test.watch();
    struct stat before {}, held {};
    REQUIRE(::stat(QFile::encodeName(test.paths.recorder), &before) == 0);
    test.remove(test.paths.program);
    test.wait(3'600 * second);
    CHECK(test.files->isMissing());
    CHECK_FALSE(test.files->isRemoved());

    test.remove(test.paths.recorder);
    REQUIRE(::fstat(test.files->recorderFile(), &held) == 0);
    CHECK(held.st_ino == before.st_ino); // it can still be started
    test.wait(3'600 * second);
    CHECK_FALSE(test.files->isRemoved()); // the desktop entry is still there

    test.remove(test.paths.desktopEntry);
    test.wait(600 * second);
    CHECK_FALSE(test.files->isRemoved());
    test.jump(8 * 3'600 * second); // asleep
    test.files->look();
    CHECK_FALSE(test.files->isRemoved());
    test.wait(570 * second);
    CHECK_FALSE(test.files->isRemoved());
    test.wait(30 * second);
    CHECK(test.files->isRemoved());
}

TEST_CASE("Build folder is never taken for a removed package")
{
    Watched test(Watched::BuildFolder);
    test.watch();
    test.remove(test.paths.program);
    test.remove(test.paths.recorder);
    test.wait(3'600 * second);
    CHECK(test.files->isMissing());
    CHECK_FALSE(test.files->isRemoved());
}
