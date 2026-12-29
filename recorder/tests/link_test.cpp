#include "played_clip.hpp"

#include <QDirIterator>

#include <csignal>

using namespace clip;
using namespace clip::handover;
using namespace clip::test;

namespace {

// The files that hold these bytes, below all folders a program of the user may write to.
QStringList filesWith(const QByteArray& bytes, const QStringList& folders)
{
    QStringList found;
    for (const QString& folder : folders) {
        for (QDirIterator files(folder, QDir::Files | QDir::Hidden | QDir::System, QDirIterator::Subdirectories); files.hasNext();) {
            QFile file(files.next());
            if (file.open(QIODevice::ReadOnly) && !file.isSequential() && file.readAll().contains(bytes))
                found << file.fileName();
        }
    }
    return found;
}

QByteArray coreLimit(qint64 pid)
{
    for (const QByteArray& line : bytesOf(QStringLiteral("/proc/%1/limits").arg(pid)).split('\n')) {
        if (line.startsWith("Max core file size"))
            return line.mid(26).simplified();
    }
    return {};
}

} // namespace

TEST_CASE("Too many waiting copies")
{
    PlayedClip clip("changes=1000000");
    clip.goAway();
    Offering offer({"--text", "text", "--loop", "--rapid", "1005", "0"});
    REQUIRE(eventually([&] { return offer.requests().size() == 1'005; }, 40'000));
    QTest::qWait(200);
    clip.listen();
    CHECK(clip.has("text 1005", 20'000));
    REQUIRE(clip.copies.size() == 1'000);
    CHECK(clip.texts().first() == "text 6");
    for (qsizetype i = 0; i < clip.copies.size(); ++i)
        CHECK(clip.copies[i].entry.formats.first().data == "text " + QByteArray::number(i + 6));
    CHECK(eventually([&] { return clip.problems == std::map<ProblemKind, int>{{ProblemKind::Lost, 5}}; }));
}

TEST_CASE("Nothing on disk before saving")
{
    // Put together here: another test may just have a copy of this program on the disk.
    const QByteArray text = "unique words " + QByteArray::number(QCoreApplication::applicationPid()) + " 48151623";
    PlayedClip clip;
    clip.holdsBack = true;
    const Offering offer({"--text", text});
    REQUIRE(clip.has(text));
    CHECK(coreLimit(clip.recorder().processId()) == "1 1 bytes");
    ::kill(static_cast<pid_t>(clip.recorder().processId()), SIGABRT);
    REQUIRE(eventually([&] { return clip.recorder().state() == QProcess::NotRunning; }));
    CHECK(filesWith(text, {QDir::homePath(), clip.runtime(), "/tmp", "/var/tmp"}) == QStringList());
}

TEST_CASE("Copies while clip is away are handed over once")
{
    PlayedClip clip;
    clip.holdsBack = true;
    const Offering first({"--text", "first"});
    REQUIRE(clip.has("first"));
    clip.goAway();
    const qint64 before = QDateTime::currentMSecsSinceEpoch();
    const Offering second({"--text", "second"});
    QTest::qWait(1'000);
    clip.holdsBack = false;
    clip.listen();
    CHECK(clip.has("second"));
    QTest::qWait(300);
    CHECK(clip.texts() == QStringList{"first", "second"});
    CHECK(clip.copies.last().entry.copiedAtMs - before < 800); // the time of the copy, not of the hand-over
    CHECK(clip.starts() == 1);

    // What is settled does not come again.
    clip.goAway();
    clip.listen();
    REQUIRE(eventually([&] { return clip.connection != nullptr; }));
    const Offering third({"--text", "third"});
    CHECK(clip.has("third"));
    CHECK(clip.copies.size() == 3);
}

TEST_CASE("Recorder names the copy that is on the clipboard")
{
    PlayedClip clip;
    CHECK(clip.present() == 0);
    {
        const Offering first({"--text", "first"});
        CHECK(clip.present() == 1);
        CHECK(clip.texts() == QStringList{"first"}); // the copy comes before the answer
    }
    CHECK(clip.present() == 0);
    {
        const Offering password({"--text", "hunter2", "--mark", "secret"});
        CHECK(clip.present() == 0);
    }
    const Offering second({"--text", "second"});
    CHECK(clip.present() == 2);
    CHECK(clip.texts() == QStringList{"first", "second"});
    clip.connection->send(Pause{true});
    const Offering third({"--text", "third"});
    CHECK(clip.present() == 0);
}
