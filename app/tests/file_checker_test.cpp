#include "file_checker.hpp"
#include "file_fixture.hpp"
#include "printing.hpp"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QSysInfo>
#include <QTemporaryDir>
#include <QTest>

#include <atomic>
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

constexpr int slowMs = 200; // instead of 2 seconds

// Files that exist, except that some do not answer until they are let go.
class Disk {
public:
    // What the threads use, for longer than a test if need be.
    struct Shared {
        std::mutex mutex;
        std::condition_variable wake;
        QSet<QByteArray> held;
        QSet<QByteArray> gone;
        std::map<QByteArray, int> asked;
    };
    std::shared_ptr<Shared> shared = std::make_shared<Shared>();

    ~Disk() { release(); }
    LookUp lookUp() const
    {
        return [shared = shared](const QByteArray& path) {
            std::unique_lock lock(shared->mutex);
            ++shared->asked[path];
            shared->wake.wait(lock, [&] { return !shared->held.contains(path); });
            return shared->gone.contains(path) ? FileFacts{FileFacts::Found::No, false, 0, 0} : FileFacts{FileFacts::Found::Yes, false, 10, 1'000};
        };
    }
    void hold(const QByteArray& path) { const std::scoped_lock lock(shared->mutex); shared->held << path; }
    void lose(const QByteArray& path) { const std::scoped_lock lock(shared->mutex); shared->gone << path; }
    void release()
    {
        { const std::scoped_lock lock(shared->mutex); shared->held.clear(); }
        shared->wake.notify_all();
    }
    int asked(const QByteArray& path) const { const std::scoped_lock lock(shared->mutex); return shared->asked[path]; }
};

QList<Drive> noDrives() { return {}; }

FileDetails known(const QByteArray& path) { return {"file://" + path, false, 10, 1'000}; }

struct Answers {
    QObject context;
    QList<QList<FileState>> all;
    FileChecker::Callback callback()
    {
        return [this](const QList<FileNow>& files) {
            QList<FileState> states;
            for (const FileNow& file : files)
                states << file.state;
            all << states;
        };
    }
    [[nodiscard]] bool wait(qsizetype count, int ms = 5'000) { return QTest::qWaitFor([&] { return all.size() >= count; }, ms); }
};

} // namespace

TEST_CASE("States of a file")
{
    const QTemporaryDir folder;
    const auto write = [&](const QString& name, const QByteArray& data) {
        QFile file(folder.path() + '/' + name);
        REQUIRE(file.open(QIODevice::WriteOnly));
        file.write(data);
        file.close();
    };
    const auto atCopyTime = [&](const QString& name) {
        const FileFacts facts = statFile(QFile::encodeName(folder.path() + '/' + name));
        REQUIRE(facts.found == FileFacts::Found::Yes);
        return FileDetails{"file://" + QFile::encodeName(folder.path() + '/' + name), facts.isFolder, facts.size, facts.modifiedMs};
    };
    QDir(folder.path()).mkpath("closed/inside");
    QDir(folder.path()).mkpath("folder");
    QList<FileDetails> files;
    for (const char* name : {"same", "longer", "touched", "deleted", "closed/file", "unknown", "replaced"}) {
        write(name, "0123456789");
        files << atCopyTime(name);
    }
    files << atCopyTime("folder");
    files[5].isFolder.reset();
    files[5].size.reset();
    files[5].modifiedMs.reset();
    write("sized", "0123456789"); // only one of the two is known
    files << atCopyTime("sized");
    files.last().modifiedMs.reset();
    files << FileDetails{"file://" + QFile::encodeName(folder.path()) + "/same/below", {}, {}, {}}; // below a file

    write("longer", "0123456789x");
    QFile touched(folder.path() + "/touched");
    REQUIRE(touched.open(QIODevice::ReadWrite));
    const QDateTime date(QDate(2026, 12, 26), QTime(18, 20));
    REQUIRE(touched.setFileTime(date, QFileDevice::FileModificationTime));
    touched.close();
    QFile::remove(folder.path() + "/deleted");
    write("folder/new", "x");
    QFile::remove(folder.path() + "/replaced");
    QDir(folder.path()).mkpath("replaced");
    QFile::setPermissions(folder.path() + "/closed", {});

    FileChecker checker;
    QList<FileNow> now;
    checker.check(files, FileChecker::Priority::Selected, &checker, [&](const QList<FileNow>& answer) { now = answer; });
    REQUIRE(QTest::qWaitFor([&] { return !now.isEmpty(); }));
    QFile::setPermissions(folder.path() + "/closed", QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    QList<FileState> states;
    for (const FileNow& file : now)
        states << file.state;
    using enum FileState;
    CHECK(states == QList<FileState>{Unchanged, Changed, Changed, NotFound, NotChecked, InPlace, Changed, InPlace, Unchanged, NotFound});
    CHECK(now[1].size == 11);
    CHECK(now[2].modifiedMs == date.toMSecsSinceEpoch());

    // In words, in the window.
    WindowTest test;
    prepare(test.file, [&](HistoryStore& store) {
        for (const FileDetails& file : files)
            REQUIRE(store.add(fileCopy({file})));
        REQUIRE(store.add(fileCopy({{"smb://server/share/a.txt", false, 10, 1'000}})));
        REQUIRE(store.add(textCopy("newer")));
    });
    test.open();
    QFile::setPermissions(folder.path() + "/closed", {});
    const auto open = qScopeGuard([&] { QFile::setPermissions(folder.path() + "/closed", QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner); });
    const Wording wording(Language::Russian);
    const QString same = "✓ Файл на месте, после копирования не менялся", notFound = "Файл не найден";
    const QString longer = wording.fullMoment(QFileInfo(folder.path() + "/longer").lastModified());
    const QStringList expected{same,
                               "Файл изменён после копирования: 11 Б, " + longer + ". Вставится новая версия",
                               "Файл изменён после копирования: 10 Б, 26 декабря 2026, 18:20. Вставится новая версия",
                               notFound,
                               "Не удалось проверить файл",
                               "✓ Файл на месте",
                               "На месте файла теперь другое. Вставится новая версия",
                               "✓ Папка на месте",
                               same,
                               notFound,
                               "Файл не на этом компьютере"};
    REQUIRE(test.list().rowCount() == expected.size() + 1);
    for (int row = 1; row < test.list().rowCount(); ++row) {
        test.view()->setCurrentIndex(test.list().index(row));
        const QString words = expected[test.list().rowCount() - 1 - row];
        INFO(words.toStdString());
        CHECK(eventually([&] { return test.window->isPreviewUpToDate() && test.label("fileState") == words; }));
    }
}

TEST_CASE("File that does not answer")
{
    Disk disk;
    disk.hold("/a/x");
    FileChecker checker(disk.lookUp(), noDrives, slowMs);
    Answers answers, other;
    QElapsedTimer clock;
    clock.start();
    for (int time = 0; time < 5; ++time) {
        checker.cancelAll(&answers.context);
        checker.check({known("/a/x")}, FileChecker::Priority::Selected, &answers.context, answers.callback());
        QTest::qWait(10);
    }
    checker.check({known("/b/y")}, FileChecker::Priority::Selected, &other.context, other.callback());
    CHECK(clock.elapsed() < slowMs); // nobody waited
    REQUIRE(other.wait(1, 1'000));
    CHECK(other.all.first() == QList{FileState::Unchanged});
    CHECK(answers.all.isEmpty());
    REQUIRE(answers.wait(1));
    CHECK(clock.elapsed() >= slowMs);
    CHECK(answers.all.first() == QList{FileState::NotChecked});
    CHECK(disk.asked("/a/x") == 1);

    // From now on the folder is known not to answer.
    clock.start();
    other.all.clear();
    checker.check({known("/a/other")}, FileChecker::Priority::Selected, &other.context, other.callback());
    REQUIRE(other.wait(1));
    CHECK(clock.elapsed() < slowMs / 2);
    CHECK(other.all.first() == QList{FileState::NotChecked});
    CHECK(disk.asked("/a/other") == 0);
    // And when it answers after all, so does what has waited for it.
    disk.release();
    REQUIRE(other.wait(2));
    CHECK(other.all.last() == QList{FileState::Unchanged});
    CHECK(disk.asked("/a/x") == 1);
}

TEST_CASE("Window answers while a file does not")
{
    Disk disk;
    disk.hold("/a/x");
    WindowTest test;
    test.outside.lookUp = disk.lookUp();
    test.outside.drives = noDrives;
    test.outside.slowMs = 500;
    prepare(test.file, [](HistoryStore& store) {
        REQUIRE(store.add(fileCopy({known("/b/y")})));
        REQUIRE(store.add(fileCopy({known("/a/x")})));
    });
    PauseMeter pauses;
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    CHECK(test.label("fileState") == u"Проверяется…");
    pauses.restart();
    test.view()->setFocus();
    for (int time = 0; time < 5; ++time) {
        test.press(time % 2 == 0 ? Qt::Key_Down : Qt::Key_Up);
        QTest::qWait(80);
    }
    CHECK(eventually([&] { return test.label("fileState") == u"✓ Файл на месте, после копирования не менялся"; }, 1'000));
    test.press(Qt::Key_Up);
    CHECK(eventually([&] { return test.label("fileState") == u"Не удалось проверить файл"; }, 2'000));
    CHECK(disk.asked("/a/x") == 1);
    CHECK(pauses.longestMs() <= 100);
    disk.release();
    CHECK(eventually([&] { return test.label("fileState") == u"✓ Файл на месте, после копирования не менялся"; }));
}

TEST_CASE("One of several files does not answer")
{
    Disk disk;
    disk.hold("/2/x");
    disk.lose("/7/x");
    QList<FileDetails> files;
    for (int i = 1; i <= 10; ++i)
        files << known('/' + QByteArray::number(i) + "/x");
    FileChecker checker(disk.lookUp(), noDrives, slowMs);
    Answers answers;
    checker.check(files, FileChecker::Priority::Selected, &answers.context, answers.callback());
    REQUIRE(answers.wait(1, slowMs * 3 / 2));
    QList<FileState> expected(10, FileState::Unchanged);
    expected[1] = FileState::NotChecked;
    expected[6] = FileState::NotFound;
    CHECK(answers.all.last() == expected);
}

TEST_CASE("Late answer is taken in")
{
    Disk disk;
    disk.hold("/a/x");
    FileChecker checker(disk.lookUp(), noDrives, slowMs);
    Answers answers;
    checker.check({known("/a/x"), known("/a/y")}, FileChecker::Priority::Selected, &answers.context, answers.callback());
    REQUIRE(answers.wait(1));
    CHECK(answers.all.last() == QList{FileState::NotChecked, FileState::NotChecked});
    QTest::qWait(slowMs);
    disk.release();
    REQUIRE(answers.wait(2));
    CHECK(answers.all.last() == QList{FileState::Unchanged, FileState::Unchanged});
    QTest::qWait(50);
    CHECK(answers.all.size() == 2);

    SECTION("but not for an action")
    {
        disk.hold("/a/x");
        QList<bool> acted;
        checker.examine<int>("/a/x", [look = disk.lookUp()] { look("/a/x"); return 1; }, &answers.context,
                             [&](const std::optional<int>& result) { acted << result.has_value(); });
        REQUIRE(QTest::qWaitFor([&] { return !acted.isEmpty(); }));
        disk.release();
        QTest::qWait(50);
        CHECK(acted == QList{false});
        checker.examine<int>("/a/x", [] { return 1; }, &answers.context, [&](const std::optional<int>& result) { acted << result.has_value(); });
        CHECK(QTest::qWaitFor([&] { return acted == QList{false, true}; }));
    }
}

TEST_CASE("Four files that hang and a fifth")
{
    Disk disk;
    FileChecker checker(disk.lookUp(), noDrives, slowMs);
    Answers hanging, fifth;
    for (const char* path : {"/1/x", "/2/x", "/3/x", "/4/x"}) {
        disk.hold(path);
        checker.check({known(path)}, FileChecker::Priority::Rows, &hanging.context, hanging.callback());
        REQUIRE(QTest::qWaitFor([&] { return disk.asked(path) == 1; })); // else the fifth would go first
    }
    checker.check({known("/5/x")}, FileChecker::Priority::Selected, &fifth.context, fifth.callback());
    REQUIRE(fifth.wait(1));
    CHECK(fifth.all.last() == QList{FileState::NotChecked});
    CHECK(disk.asked("/5/x") == 0);
    disk.release();
    REQUIRE(fifth.wait(2));
    CHECK(fifth.all.last() == QList{FileState::Unchanged});
}

TEST_CASE("Checker ends while a file hangs")
{
    Disk disk;
    disk.hold("/a/x");
    auto checker = std::make_unique<FileChecker>(disk.lookUp(), noDrives, slowMs);
    Answers answers;
    checker->check({known("/a/x")}, FileChecker::Priority::Selected, &answers.context, answers.callback());
    REQUIRE(QTest::qWaitFor([&] { return disk.asked("/a/x") == 1; }));
    QElapsedTimer clock;
    clock.start();
    checker.reset();
    CHECK(clock.elapsed() < 100);
    disk.release();
    QTest::qWait(100);
    CHECK(answers.all.isEmpty());
}

TEST_CASE("Drives on the network")
{
    const QList<Drive> drives = parseDrives(
        "22 1 0:20 / / rw,relatime shared:1 - btrfs /dev/sda1 rw\n"
        "30 22 0:30 / /mnt/my\\040share rw shared:2 master:1 - cifs //server/share rw\n"
        "31 30 0:31 / /mnt/my\\040share/local rw - ext4 /dev/sdb1 rw\n"
        "32 22 0:32 / /run/usb rw - fuseblk /dev/sdc1 rw\n"
        "33 22 0:33 / /home/u/far rw - fuse.sshfs u@host: rw\n"
        "34 22 0:34 / /auto rw - autofs systemd-1 rw\n"
        "35 22 0:35 / /over rw - nfs4 server:/x rw\n"
        "36 35 0:36 / /over rw - ext4 /dev/sdd rw\n"
        "broken line\n");
    CHECK(drives.size() == 8);
    const FileChecker checker(statFile, [&] { return drives; });
    for (const auto& [uri, isOnNetwork] : std::initializer_list<std::pair<const char*, bool>>{
             {"file:///home/u/a", false},
             {"file:///mnt/my%20share/a", true},
             {"file:///mnt/my%20share", true},
             {"file:///mnt/my%20shares/a", false},
             {"file:///mnt/my%20share/local/a", false},
             {"file:///run/usb/a", false},
             {"file:///home/u/far/b/c", true},
             {"file:///home/u/x/../far/c", true},
             {"file:///auto/a", true},
             {"file:///over/a", false}, // hidden below another drive
             {"smb://server/a", false},
         }) {
        INFO(uri);
        CHECK(checker.isOnNetwork(uri) == isOnNetwork);
    }
    // Two files on one such drive are never asked for at the same time, whatever their folders.
    Disk disk;
    disk.hold("/home/u/far/1/x");
    FileChecker careful(disk.lookUp(), [&] { return drives; }, slowMs);
    Answers answers;
    careful.check({known("/home/u/far/1/x"), known("/home/u/far/2/x"), known("/home/u/3/x")}, FileChecker::Priority::Selected, &answers.context,
                  answers.callback());
    REQUIRE(answers.wait(1));
    CHECK(answers.all.last() == QList{FileState::NotChecked, FileState::NotChecked, FileState::Unchanged});
    CHECK(disk.asked("/home/u/far/2/x") == 0);
}

TEST_CASE("Local paths of addresses")
{
    CHECK(FileChecker::localPath("file:///a/b%20c%FF") == QByteArray("/a/b c\xff"));
    CHECK(FileChecker::localPath("file://localhost/a") == QByteArray("/a"));
    CHECK(FileChecker::localPath("file://" + QSysInfo::machineHostName().toUtf8().toUpper() + "/a") == QByteArray("/a"));
    CHECK(FileChecker::localPath("file:/a") == QByteArray("/a"));
    for (const char* uri : {"file://otherhost/a", "smb://server/a", "http://localhost/a", "/a", "file:a", "file://", "", "file:///a%00b"}) {
        INFO(uri);
        CHECK_FALSE(FileChecker::localPath(uri));
    }
    // Addresses that are not local are never looked up.
    Disk disk;
    FileChecker checker(disk.lookUp(), noDrives, slowMs);
    Answers answers;
    checker.check({FileDetails{"smb://server/a", {}, {}, {}}}, FileChecker::Priority::Selected, &answers.context, answers.callback());
    REQUIRE(answers.wait(1, slowMs / 2));
    CHECK(answers.all.last() == QList{FileState::NotChecked});
    CHECK(disk.shared->asked.empty());
}
