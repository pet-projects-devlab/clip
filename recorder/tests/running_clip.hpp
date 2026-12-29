#pragma once

#include "offer.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include <csignal>

#include <sys/resource.h>

namespace clip::test {

// The programs that run from this file, also those nobody here has started.
inline QList<qint64> processesOf(const QString& program)
{
    QList<qint64> result;
    for (const QString& name : QDir(QStringLiteral("/proc")).entryList(QDir::Dirs)) {
        bool isProcess = false;
        const qint64 pid = name.toLongLong(&isProcess);
        // An ended process whose parent has not noticed yet has no program any more.
        if (isProcess && QFile::symLinkTarget(QStringLiteral("/proc/%1/exe").arg(pid)) == program)
            result << pid;
    }
    return result;
}

inline void killProcess(qint64 pid, int signal = SIGKILL)
{
    REQUIRE(pid > 0);
    REQUIRE(::kill(static_cast<pid_t>(pid), signal) == 0);
}

// How many windows of this program the display shows.
int windowsOf(qint64 pid);

// The real programs clip and clip-recorder, in folders of their own: a copy of them, so that they cannot be mixed up
// with those of tests that run at the same time.
class RunningClip {
public:
    // Quitting is this test program in the part of clip: the same, but it quits when it reads a letter,
    // and tells what its window shows.
    enum Program { Real, Quitting };

    explicit RunningClip(Program program = Real, const QStringList& settings = {}, const QString& installedIn = {})
    {
        const QString original = program == Quitting ? QCoreApplication::applicationFilePath()
            : installedIn.isEmpty()                  ? QStringLiteral(CLIP_PROGRAM)
                                                     : installedIn + "/clip";
        const QString recorder = installedIn.isEmpty() ? QStringLiteral(CLIP_RECORDER) : installedIn + "/clip-recorder";
        for (const char* folder : {"bin", "config", "data", "runtime"})
            REQUIRE(QDir(m_folder.path()).mkdir(QString::fromLatin1(folder), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        REQUIRE(QDir(m_folder.path()).mkpath("share/applications"));
        QFile entry(m_folder.filePath("share/applications/org.clip.Clip.desktop")); // Clip only looks whether it is there
        REQUIRE(entry.open(QIODevice::WriteOnly));
        REQUIRE(QFile::copy(original, clipProgram()));
        REQUIRE(QFile::copy(recorder, recorderProgram()));
        environment = QProcessEnvironment::systemEnvironment();
        environment.insert("XDG_RUNTIME_DIR", m_folder.filePath("runtime"));
        environment.insert("XDG_CONFIG_HOME", m_folder.filePath("config"));
        environment.insert("XDG_DATA_HOME", m_folder.filePath("data"));
        environment.remove("QT_QPA_PLATFORM");
        for (const QString& setting : settings)
            environment.insert(setting.section('=', 0, 0), setting.section('=', 1));
        start();
    }
    ~RunningClip() { end(); }

    void end()
    {
        // Both at once, else the one that is left starts the other again.
        const auto all = [this] { // also those whose files have been replaced or removed
            const QString gone = QStringLiteral(" (deleted)");
            return clips() + recorders() + processesOf(clipProgram() + gone) + processesOf(recorderProgram() + gone);
        };
        for (int i = 0; i < 20 && !all().isEmpty(); ++i) {
            for (const qint64 pid : all())
                ::kill(static_cast<pid_t>(pid), SIGKILL);
            QTest::qWait(50);
        }
        process.waitForFinished();
    }

    void start(const QStringList& arguments = {"--background"})
    {
        process.setProcessEnvironment(environment);
        process.setChildProcessModifier([] { // as in a system where crash dumps are off, but not for good
            const rlimit cores{0, 1};
            ::setrlimit(RLIMIT_CORE, &cores);
        });
        // A file, because a pipe would end with this process, and with it a clip that the recorder starts and that writes to it.
        process.setStandardErrorFile(m_folder.filePath("errors"), QIODevice::Append);
        process.start(clipProgram(), arguments);
        const bool isUp = eventually([&] { return isRecording(); }, 10'000);
        INFO("clip: " << clips().size() << ", clip-recorder: " << recorders().size() << ", said: " << errors().toStdString());
        REQUIRE(isUp);
    }

    QString clipProgram() const { return QFileInfo(m_folder.path()).canonicalFilePath() + "/bin/clip"; }
    QString recorderProgram() const { return QFileInfo(m_folder.path()).canonicalFilePath() + "/bin/clip-recorder"; }
    QList<qint64> clips() const { return processesOf(clipProgram()); }
    QList<qint64> recorders() const { return processesOf(recorderProgram()); }

    // Whether one of each runs and they are connected.
    bool isRecording() const
    {
        int connections = 0;
        // Qt gives the socket its final name only after it is open, and the system lists the first one.
        const QByteArray folder = ' ' + QFile::encodeName(environment.value("XDG_RUNTIME_DIR") + "/clip/");
        for (const QByteArray& line : bytesOf("/proc/net/unix").split('\n'))
            connections += line.contains(folder) && !line.contains("extension.sock") && !line.contains("window.sock") && line.simplified().split(' ').value(5) == "03";
        return connections == 1 && clips().size() == 1 && recorders().size() == 1;
    }

    // What all of them have written to their error output.
    QByteArray errors() const { return bytesOf(m_folder.filePath("errors")); }

    QString history() const { return m_folder.filePath("data/clip/history.db"); }
    // Whether both have ended, and stay so.
    [[nodiscard]] bool haveEnded(int ms)
    {
        if (!eventually([&] { return (clips() + recorders()).isEmpty(); }, ms))
            return false;
        QTest::qWait(2'500);
        return (clips() + recorders()).isEmpty();
    }

    // The titles in the history, the newest first.
    QStringList titles() const
    {
        if (!QFile::exists(history()))
            return {};
        Database db(history(), SQLITE_OPEN_READWRITE);
        sqlite3_busy_timeout(db.handle(), 5'000); // clip has the file for itself while it writes it anew
        QStringList result;
        Statement rows = db.prepare("SELECT title FROM entry WHERE deletion IS NULL ORDER BY position DESC");
        while (rows.step())
            result << rows.text(0);
        return result;
    }
    [[nodiscard]] bool has(const QStringList& titles, int ms = 5'000)
    {
        return eventually([&] { return this->titles() == titles; }, ms);
    }

    // Whether one more copy arrives.
    [[nodiscard]] bool records(const QString& text)
    {
        const Offering offer({"--text", text});
        return eventually([&] { return titles().value(0) == text; });
    }

    QProcessEnvironment environment;
    QProcess process; // the clip of the start

private:
    QTemporaryDir m_folder;
};

} // namespace clip::test
