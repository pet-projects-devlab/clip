#include "program_fixture.hpp"

#include "running_program.hpp"

#include <QTemporaryFile>

#include <fcntl.h>
#include <unistd.h>

using namespace clip;
using namespace clip::test;
using recorder::fileRunByMono;
using recorder::runningProgram;

namespace {

// What is told of this command line, and how much of it was read.
std::pair<QString, qint64> read(const QByteArray& commandLine)
{
    QTemporaryFile file;
    REQUIRE(file.open());
    file.write(commandLine);
    file.flush();
    const int descriptor = ::open(QFile::encodeName(file.fileName()).constData(), O_RDONLY | O_CLOEXEC);
    const QString found = fileRunByMono(descriptor);
    const qint64 end = ::lseek(descriptor, 0, SEEK_CUR);
    ::close(descriptor);
    return {found, end};
}

QByteArray line(const QByteArrayList& arguments) { return arguments.join('\0') + '\0'; }

} // namespace

TEST_CASE("Program file in the command line of Mono")
{
    const QByteArray start = line({"/usr/bin/cli", "/usr/lib/keepass2/KeePass.exe"});
    CHECK(read(start + line({"-pw:hidden", "Other.exe"})) == std::pair(QStringLiteral("KeePass"), qint64(start.size()))); // the password is not even read
    CHECK(read(line({"mono", "--debug", "--config", "/etc/some.exe", "-O=all", "Vault.EXE"})).first == "Vault");
    CHECK(read(line({"mono", "/opt/my program/Vault"})).first == "Vault");
    CHECK(read(line({"mono", "/opt/Х/Сейф.exe"})).first == QStringLiteral("Сейф"));
    CHECK(read({}).first.isEmpty());
    CHECK(read(line({"mono"})).first.isEmpty());
    CHECK(read(line({"mono", "--version"})).first.isEmpty());
    CHECK(read(line({"mono", "/"})).first.isEmpty());
    CHECK(read("mono\0/usr/lib/KeeP").first.isEmpty());
    CHECK(read(QByteArray("mono") + '\0' + "/usr/lib/KeeP").first.isEmpty()); // cut
    const auto [name, end] = read(line({"mono", QByteArray(100'000, 'x')}));
    CHECK((name.isEmpty() && end <= 5'000));
}

TEST_CASE("Program that a process runs")
{
    const X11Client x11;
    const MonoProgram mono;
    auto vault = std::make_unique<Offering>(mono.options({"--text", "x"}), mono.path());
    const qint64 pid = vault->pid();
    CHECK(runningProgram(pid).name == "KeePass");
    CHECK(runningProgram(pid).isRunByMono);
    const Offering other({"/usr/lib/keepass2/KeePass.exe", "--window", "org.example.one", "--text", "x"});
    CHECK(runningProgram(other.pid()).name == "clip-offer");
    CHECK_FALSE(runningProgram(other.pid()).isRunByMono);

    REQUIRE(QFile::remove(mono.path())); // as after an update
    CHECK(runningProgram(pid).name == "KeePass");
    vault.reset();
    CHECK(runningProgram(pid).name.isEmpty());
    for (const qint64 nobody : {0, -1})
        CHECK(runningProgram(nobody).name.isEmpty());
    const Offering hidden({"--hidden", "--text", "x"}); // it forbids others to look, as KeePassXC does
    CHECK(runningProgram(hidden.pid()).name.isEmpty());

    QElapsedTimer timer;
    timer.start();
    for (int i = 0; i < 1'000; ++i)
        runningProgram(other.pid());
    const double each = static_cast<double>(timer.nsecsElapsed()) / 1e9; // ms
    WARN("a look at a process takes " << each << " ms");
    CHECK(each < 1);
}
