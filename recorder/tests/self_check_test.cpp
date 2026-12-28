#include "running_clip.hpp"
#include "kwin.hpp"

#include <QRegularExpression>
#include <QSysInfo>

#include <pwd.h>

using namespace clip;
using namespace clip::test;

namespace {

struct Answer {
    int code = -1;
    QString output, errors;
};

// Without any display, unless `more` names one.
Answer call(const QString& program, const QStringList& arguments, const QStringList& more = {})
{
    QProcess process;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    for (const char* name : {"DISPLAY", "WAYLAND_DISPLAY", "QT_QPA_PLATFORM"})
        environment.remove(name);
    for (const QString& setting : more)
        environment.insert(setting.section('=', 0, 0), setting.section('=', 1));
    process.setProcessEnvironment(environment);
    process.start(program, arguments);
    REQUIRE(process.waitForFinished(15'000));
    REQUIRE(process.exitStatus() == QProcess::NormalExit);
    return {process.exitCode(), QString::fromUtf8(process.readAllStandardOutput()), QString::fromUtf8(process.readAllStandardError())};
}

// clip in a folder of its own, so that something else can stand beside it.
class Pair {
public:
    Pair() { REQUIRE(QFile::copy(QStringLiteral(CLIP_PROGRAM), clip())); }
    QString clip() const { return m_folder.filePath("clip"); }
    QString recorder() const { return m_folder.filePath("clip-recorder"); }
    void useRealRecorder() const { REQUIRE(QFile::copy(QStringLiteral(CLIP_RECORDER), recorder())); }
    void useRecorder(const QByteArray& script) const
    {
        QFile::remove(recorder());
        QFile file(recorder());
        REQUIRE(file.open(QIODevice::WriteOnly));
        file.write("#!/bin/sh\n" + script);
        file.close();
        file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }

private:
    QTemporaryDir m_folder;
};

const QString version = QStringLiteral(CLIP_VERSION);

} // namespace

TEST_CASE("Version is shown")
{
    RunningClip running;
    REQUIRE(running.records("before"));
    const QList<qint64> programs = running.clips() + running.recorders();
    Database other(running.history(), SQLITE_OPEN_READWRITE);
    other.exec("BEGIN EXCLUSIVE");
    // In the same session and with the same history as the other Clip.
    const QStringList same{"XDG_RUNTIME_DIR=" + running.environment.value("XDG_RUNTIME_DIR"),
                           "XDG_DATA_HOME=" + running.environment.value("XDG_DATA_HOME"),
                           "XDG_CONFIG_HOME=" + running.environment.value("XDG_CONFIG_HOME"), "DISPLAY=" + qEnvironmentVariable("DISPLAY")};
    for (const QStringList& arguments : {QStringList{"--version"}, QStringList{"--quick", "--version"}, QStringList{"--version", "--check"}}) {
        const Answer answer = call(CLIP_PROGRAM, arguments, same);
        CHECK(answer.output == "clip " + version + '\n');
        CHECK(answer.code == 0);
    }
    CHECK(call(CLIP_RECORDER, {"--version"}, same).output == "clip-recorder " + version + '\n');
    const Answer check = call(CLIP_PROGRAM, {"--check"}, same);
    INFO(check.output.toStdString());
    CHECK(check.code == 0);
    const QStringList lines = check.output.split('\n');
    CHECK(lines.contains("clip " + version));
    CHECK(lines.contains("clip-recorder " + version));
    CHECK(lines.count(QStringLiteral("built with Qt " QT_VERSION_STR ", running Qt ") + qVersion()) == 2);
    other.exec("ROLLBACK");

    CHECK(running.clips() + running.recorders() == programs);
    CHECK(windowsOf(programs.first()) == 0);
    CHECK(running.titles() == QStringList{"before"});
    CHECK(running.records("after"));
}

TEST_CASE("Programs of two versions")
{
    const Pair pair;
    const auto says = [&](const QString& what) {
        const Answer answer = call(pair.clip(), {"--check"});
        INFO(answer.output.toStdString());
        CHECK(answer.code == 1);
        CHECK(answer.output.contains(what));
        CHECK(answer.output.startsWith("clip " + version + '\n'));
    };
    says("clip-recorder: is missing");
    pair.useRecorder("echo clip-recorder 0.0.1; echo 'built with Qt 6.8.2, running Qt 6.8.2'; echo 'Wayland: fits'");
    says("clip-recorder: has another version, 0.0.1");
    pair.useRecorder("kill -SEGV $$");
    says("clip-recorder: does not start");
    pair.useRecorder("exit 127");
    says("clip-recorder: does not start");
    pair.useRecorder("exec sleep 60");
    says("clip-recorder: does not answer");
    REQUIRE(QFile::setPermissions(pair.recorder(), QFile::ReadOwner));
    says("clip-recorder: does not start");
}

TEST_CASE("Check can be shown to others")
{
    const Pair pair;
    const auto namesNobody = [&](int code) {
        // A display that is not there and searching for plug-ins make Qt talk.
        const Answer answer = call(pair.clip(), {"--check"}, {"WAYLAND_DISPLAY=/run/nobody/wayland-7", "QT_DEBUG_PLUGINS=1"});
        INFO(answer.output.toStdString() << "errors: " << answer.errors.toStdString());
        CHECK(answer.code == code);
        const QString all = answer.output + answer.errors;
        CHECK_FALSE(all.contains('/'));
        CHECK_FALSE(all.contains(QSysInfo::machineHostName()));
        const passwd* const user = ::getpwuid(::getuid());
        REQUIRE(user);
        const QRegularExpression name("\\b" + QRegularExpression::escape(QString::fromLocal8Bit(user->pw_name)) + "\\b");
        CHECK_FALSE(all.contains(name));
    };
    namesNobody(1);
    pair.useRealRecorder();
    namesNobody(0);
    pair.useRecorder("echo /home/somebody/secret >&2; echo /home/somebody; exit 1");
    namesNobody(1);
    pair.useRecorder("echo clip-recorder " + version.toUtf8() + "; echo 'built with Qt 6.8.2, running Qt 6.8.2'; echo 'Wayland: not looked at'; "
                     "echo /home/somebody/secret | tee /dev/stderr");
    namesNobody(0);
}

TEST_CASE("Check without a desktop")
{
    for (const QStringList& display : {QStringList(), QStringList{"WAYLAND_DISPLAY=wayland-of-nobody"}}) {
        const Answer answer = call(CLIP_PROGRAM, {"--check"}, display);
        INFO(answer.output.toStdString());
        CHECK(answer.code == 0);
        CHECK(answer.output.count("Wayland: not looked at\n") == 2);
    }
}

TEST_CASE("Check says whether Qt fits")
{
    const KWin kwin;
    const QStringList desktop{"WAYLAND_DISPLAY=" + qEnvironmentVariable("WAYLAND_DISPLAY")};
    const Answer fits = call(CLIP_PROGRAM, {"--check"}, desktop);
    CHECK(fits.output.count("Wayland: fits\n") == 2);
    CHECK(fits.code == 0);
    const Answer other = call(CLIP_PROGRAM, {"--check"}, desktop + QStringList{"CLIP_TEST_TIMES=connection=0"});
    CHECK(other.output.count("Wayland: does not fit\n") == 2);
    CHECK(other.code == 3);
}
