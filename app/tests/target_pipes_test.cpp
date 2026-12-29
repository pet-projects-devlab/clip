#include "target_pipes.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <functional>
#include <string>

using clip::app::TargetPipes;
using Look = TargetPipes::Look;

namespace {

// A folder like /proc that the test fills.
class Processes {
public:
    ~Processes() // else the hidden folders would stay
    {
        for (const QString& pid : QDir(m_folder.path()).entryList(QDir::Dirs | QDir::NoDotAndDotDot))
            show(pid.toLongLong());
    }

    void add(qint64 pid, qint64 parent, const QList<int>& pipes, int started = 100)
    {
        const QString folder = at(pid);
        QDir(folder).removeRecursively();
        REQUIRE(QDir().mkpath(folder + "/fd"));
        QFile stat(folder + "/stat");
        REQUIRE(stat.open(QIODevice::WriteOnly));
        // As the system writes it, for a program whose name is "a) b (c".
        stat.write(QByteArray::number(pid) + " (a) b (c) S " + QByteArray::number(parent) + " 1 1 0 -1 4194304 0 0 0 0 0 0 0 0 20 0 1 0 "
                   + QByteArray::number(started) + " 1000 10\n");
        REQUIRE(QFile::link("/dev/null", folder + "/fd/0"));
        REQUIRE(QFile::link("socket:[77]", folder + "/fd/1"));
        for (const int pipe : pipes)
            open(pid, pipe);
    }
    void open(qint64 pid, int pipe) { REQUIRE(QFile::link(QStringLiteral("pipe:[%1]").arg(pipe), QStringLiteral("%1/fd/%2").arg(at(pid)).arg(pipe + 10))); }
    void hide(qint64 pid) { REQUIRE(QFile::setPermissions(at(pid) + "/fd", {})); }
    void show(qint64 pid) { QFile::setPermissions(at(pid) + "/fd", QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner); }
    void end(qint64 pid) { REQUIRE(QDir(at(pid)).removeRecursively()); }
    QByteArray path() const { return QFile::encodeName(m_folder.path()); }

private:
    QString at(qint64 pid) const { return m_folder.filePath(QString::number(pid)); }

    QTemporaryDir m_folder;
};

// A shell that opens a pipe when it is told to. Its own input and output are pipes, too.
class Shell {
public:
    explicit Shell(const QString& bash, const QString& script)
    {
        m_process.start(bash, {"-c", script});
        REQUIRE(m_process.waitForStarted());
        REQUIRE(next() == "ready");
    }
    ~Shell()
    {
        m_process.closeWriteChannel();
        CHECK(m_process.waitForFinished(5'000));
    }
    qint64 pid() const { return m_process.processId(); }
    void go()
    {
        m_process.write("go\n");
        REQUIRE(next() == "done");
    }

private:
    QByteArray next()
    {
        while (!m_process.canReadLine()) {
            if (!m_process.waitForReadyRead(5'000))
                return {};
        }
        return m_process.readLine().trimmed();
    }
    QProcess m_process;
};

} // namespace

TEST_CASE("New pipes of a process")
{
    struct Row {
        std::string name;
        std::function<void(Processes&)> meanwhile;
        Look expected;
    };
    const auto [name, meanwhile, expected] = GENERATE(values<Row>({
        {"nothing has changed", [](Processes&) {}, Look::None},
        {"a new pipe", [](Processes& all) { all.open(100, 9); }, Look::New},
        {"in a child", [](Processes& all) { all.open(200, 9); }, Look::New},
        {"in a child of a child", [](Processes& all) { all.open(300, 9); }, Look::New},
        {"in another process", [](Processes& all) { all.open(400, 9); }, Look::None},
        {"one that a child had goes to the process", [](Processes& all) { all.open(100, 2); }, Look::None},
        {"in a child that has come since", [](Processes& all) { all.add(500, 100, {9}); }, Look::None},
        {"the files cannot be looked at any more", [](Processes& all) { all.open(100, 9); all.hide(100); }, Look::Unreadable},
        {"but a child has a new pipe", [](Processes& all) { all.hide(100); all.open(200, 9); }, Look::New},
        {"those of a child cannot be looked at", [](Processes& all) { all.hide(200); }, Look::None},
        {"a child could not be looked at before", [](Processes& all) { all.show(600); }, Look::None},
        {"the process has ended", [](Processes& all) { all.end(100); }, Look::Unreadable},
        {"its number belongs to another one", [](Processes& all) { all.add(100, 1, {9}, 101); }, Look::Unreadable},
        {"a child has ended", [](Processes& all) { all.end(200); }, Look::None},
        {"the number of a child belongs to another one", [](Processes& all) { all.add(200, 1, {9}, 101); }, Look::None},
    }));
    INFO(name);
    Processes all;
    all.add(1, 0, {});
    all.add(100, 1, {1});
    all.add(200, 100, {2});
    all.add(300, 200, {3});
    all.add(400, 1, {4});
    all.add(600, 100, {6});
    all.hide(600);
    TargetPipes pipes(0, all.path());
    CHECK(pipes.look() == Look::Unreadable); // nothing has been prepared
    pipes.prepare(100);
    CHECK(pipes.look() == Look::None);
    meanwhile(all);
    CHECK(pipes.look() == expected);
}

TEST_CASE("Process that cannot be looked at before the paste")
{
    Processes all;
    all.add(100, 1, {1});
    all.hide(100);
    TargetPipes pipes(0, all.path());
    pipes.prepare(100);
    all.show(100);
    all.open(100, 9);
    CHECK(pipes.look() == Look::Unreadable);
    pipes.prepare(100); // the next paste
    CHECK(pipes.look() == Look::None);
    pipes.prepare(999); // there is none
    CHECK(pipes.look() == Look::Unreadable);
}

TEST_CASE("Looks on a busy computer still count")
{
    Processes all;
    all.add(100, 1, {1});
    TargetPipes pipes(60, all.path(), 200); // both have been longer under load: 76 and 208 ms
    pipes.prepare(100);
    CHECK(pipes.look() == Look::None);
    all.open(100, 9);
    CHECK(pipes.look() == Look::New);
}

TEST_CASE("Preparation that takes too long is given up")
{
    Processes all;
    all.add(100, 1, {1});
    TargetPipes pipes(0, all.path(), 800);
    QElapsedTimer clock;
    clock.start();
    pipes.prepare(100);
    CHECK(clock.elapsed() < 700); // 300 ms on a computer that has time
    all.open(100, 9);
    CHECK(pipes.look() == Look::Unreadable);
}

TEST_CASE("Look that takes too long is given up")
{
    Processes all;
    all.add(100, 1, {1});
    TargetPipes pipes(500, all.path());
    pipes.prepare(100);
    all.open(100, 9);
    for (int i = 0; i < 3; ++i) { // while the thread is still busy with the first one
        QElapsedTimer clock;
        clock.start();
        CHECK(pipes.look() == Look::Unreadable);
        CHECK(clock.elapsed() < 400); // 100 ms on a computer that has time
    }
}

TEST_CASE("New pipes of real processes")
{
    const QString bash = QStandardPaths::findExecutable("bash");
    TargetPipes pipes;
    const QString openPipe = "echo ready; read x; exec 9< <(sleep 0.1); echo done; read x";
    {
        Shell shell(bash, openPipe);
        pipes.prepare(shell.pid());
        CHECK(pipes.look() == Look::None);
        shell.go();
        CHECK(pipes.look() == Look::New);
    }
    {
        Shell shell(bash, "( " + openPipe + " ); true"); // the reader is a child
        pipes.prepare(shell.pid());
        CHECK(pipes.look() == Look::None);
        shell.go();
        CHECK(pipes.look() == Look::New);
    }
    {
        // The system lets nobody see the files of a program whose own file cannot be read.
        const QTemporaryDir folder;
        const QString copy = folder.filePath("bash");
        REQUIRE(QFile::copy(bash, copy));
        REQUIRE(QFile::setPermissions(copy, QFile::ExeOwner));
        Shell shell(copy, openPipe);
        pipes.prepare(shell.pid());
        shell.go();
        CHECK(pipes.look() == Look::Unreadable);
    }
}
