#include "file_actions.hpp"
#include "file_fixture.hpp"
#include "file_view.hpp"
#include "helpers.hpp"
#include "pictures.hpp"
#include "window_fixture.hpp"

#include <QDBusConnection>
#include <QDBusContext>

#include <filesystem>
#include <sys/stat.h>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

// An `xdg-open` that only notes what it is asked for. Qt looks for it once, so all tests share it.
class Desktop {
public:
    Desktop()
    {
        QFile script(folder() + "/xdg-open");
        if (!script.exists()) {
            REQUIRE(script.open(QIODevice::WriteOnly));
            script.write("#!/bin/sh\nprintf '%s %s\\n' \"$#\" \"$1\" >> \"${0%/*}/opened\"\n");
            script.close();
            REQUIRE(script.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        }
        QFile::remove(folder() + "/opened");
        qputenv("PATH", folder().toUtf8() + ':' + m_path);
    }
    ~Desktop() { qputenv("PATH", m_path); }

    // The paths, and nothing but addresses of files, one for every call.
    QList<QByteArray> opened() const
    {
        QFile file(folder() + "/opened");
        QList<QByteArray> paths;
        if (!file.open(QIODevice::ReadOnly))
            return paths;
        for (const QByteArray& line : file.readAll().split('\n')) {
            if (line.isEmpty())
                continue;
            REQUIRE(line.startsWith("1 file:///"));
            REQUIRE_FALSE((line.contains('#') || line.contains('?')));
            paths << QByteArray::fromPercentEncoding(line.sliced(9));
        }
        return paths;
    }

private:
    static QString folder()
    {
        static const QTemporaryDir folder;
        return folder.path();
    }
    const QByteArray m_path = qgetenv("PATH");
};

// The file manager on the bus of the test.
class FileManager : public QObject, protected QDBusContext {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.FileManager1")
public:
    enum class Answer { Good, Error, None };
    explicit FileManager(Answer answer = Answer::Good) : m_answer(answer)
    {
        REQUIRE(m_bus.registerObject("/org/freedesktop/FileManager1", this, QDBusConnection::ExportAllSlots));
        REQUIRE(m_bus.registerService("org.freedesktop.FileManager1"));
    }
    ~FileManager() override
    {
        m_bus.unregisterService("org.freedesktop.FileManager1");
        m_bus.unregisterObject("/org/freedesktop/FileManager1");
    }
    QStringList shown;

public slots:
    void ShowItems(const QStringList& addresses, const QString& activation)
    {
        CHECK(activation.isEmpty());
        shown << addresses;
        if (m_answer == Answer::Error)
            sendErrorReply(QDBusError::Failed, "no");
        else if (m_answer == Answer::None)
            setDelayedReply(true);
    }

private:
    const Answer m_answer;
    QDBusConnection m_bus = QDBusConnection::connectToBus(QDBusConnection::SessionBus, "file manager"); // of its own, as another program
};

[[nodiscard]] bool fails(const WindowTest& test, const QString& words)
{
    return eventually([&] { return test.child("changeFailed")->isVisible() && test.label("changeFailed") == words; });
}

void choose(WindowTest& test, int row)
{
    test.view()->setCurrentIndex(test.list().index(row));
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
}

const char* const program = "Clip не запускает программы. Нажмите «Показать в папке».";
const char* const unknown = "Не удалось определить тип файла, поэтому Clip его не открывает. Нажмите «Показать в папке».";
const char* const elsewhere = "Файл не на этом компьютере, Clip его не открывает. Нажмите «Показать в папке».";

void setExecutable(const Files& files, const QString& name)
{
    REQUIRE(QFile::setPermissions(files.path(name), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
}

} // namespace

TEST_CASE("File is opened with its program")
{
    const Desktop desktop;
    const Files files;
    const QByteArray folder = QFile::encodeName(files.path()) + '/';
    const QByteArray odd = folder + "a \xff\xfe.txt";
    QList<QByteArray> paths{folder + "a \"b\" 100% #1?.docx", odd, folder + "drive.docx", folder + "script.sh", folder + "folder.app", folder + "empty"};
    files.write("a \"b\" 100% #1?.docx", "PK\x03\x04 document");
    QFile::remove(files.path("x"));
    {
        std::FILE* file = std::fopen(odd.constData(), "w");
        REQUIRE(file);
        std::fputs("text", file);
        std::fclose(file);
    }
    files.write("drive.docx", "PK\x03\x04 document");
    setExecutable(files, "drive.docx");
    files.write("script.sh", "#!/bin/sh\n");
    REQUIRE(QDir().mkpath(files.path("folder.app")));
    files.write("empty", "");
    WindowTest test;
    prepare(test.file, [&](HistoryStore& store) {
        for (const QByteArray& path : paths)
            REQUIRE(store.add(fileCopy({{"file://" + path.toPercentEncoding("/"), {}, {}, {}}})));
    });
    test.open();
    for (int row = 0; row < paths.size(); ++row) {
        choose(test, row);
        test.child("openFile")->setFocus();
        test.press(Qt::Key_Return);
        REQUIRE(eventually([&] { return desktop.opened().size() == row + 1; }));
        CHECK(desktop.opened().last() == paths[paths.size() - 1 - row]);
        CHECK(test.child("openFile")->hasFocus()); // looking it up does not take the focus away
    }
    QTest::qWait(200);
    CHECK(desktop.opened().size() == paths.size());
    CHECK_FALSE(test.child("changeFailed")->isVisible());
}

TEST_CASE("Programs are not started")
{
    const Desktop desktop;
    const Files files;
    const QByteArray entry = "[Desktop Entry]\nType=Application\nExec=/bin/true\n";
    struct Case {
        QString name;
        QByteArray data;
        QString words;
        bool isExecutable = false;
    };
    const QList<Case> cases{
        {"Отчёт.docx", "\x7f" "ELF\x02\x01", program},
        {"setup.txt", "MZ\x90", program},
        {"a.EXE", "text", program},
        {"entry.desktop", entry, program},
        {"a.txt", "\n# a comment\n\n" + entry, program},
        {"Program.AppImage", "text", program},
        {"setup.msi", "\xd0\xcf\x11\xe0", program},
        {"program.jar", "PK\x03\x04", program},
        {"script", "#!/bin/sh\ntrue\n", program, true},
        {"script.py", "print(1)\n", program, true},
    };
    WindowTest test;
    QStringList expected;
    prepare(test.file, [&](HistoryStore& store) {
        const auto add = [&](const FileDetails& file, const QString& words) {
            REQUIRE(store.add(fileCopy({file})));
            expected.prepend(words);
        };
        for (const Case& one : cases) {
            files.write(one.name, one.data);
            if (one.isExecutable)
                setExecutable(files, one.name);
            add(files.details(one.name), one.words);
        }
        REQUIRE(QFile::link(files.path("entry.desktop"), files.path("a.docx")));
        add(files.details("a.docx"), program);
        REQUIRE(::mkfifo(QFile::encodeName(files.path("pipe")).constData(), 0600) == 0);
        add({files.uriOf(files.path("pipe")), {}, {}, {}}, unknown);
        const FileDetails closed = files.made("closed.txt");
        REQUIRE(QFile::setPermissions(files.path("closed.txt"), {}));
        add(closed, unknown);
        add({"smb://server/share/a.docx", {}, {}, {}}, elsewhere);
    });
    test.open();
    for (int row = 0; row < expected.size(); ++row) {
        choose(test, row);
        INFO(test.selected().toStdString());
        test.click("openFile");
        CHECK(fails(test, expected[row]));
        test.click("changeFailedDismiss");
    }
    QTest::qWait(300);
    CHECK(desktop.opened().isEmpty());
}

TEST_CASE("File to open does not answer or is gone")
{
    const Desktop desktop;
    const Files files;
    const FileDetails gone = files.made("gone.txt"), slow = files.made("slow.txt");
    WindowTest test;
    test.outside.slowMs = 400;
    test.outside.examine = [](const QByteArray& path) {
        if (path.endsWith("slow.txt"))
            std::this_thread::sleep_for(std::chrono::milliseconds(900));
        return examineFile(path);
    };
    prepare(test.file, [&](HistoryStore& store) {
        REQUIRE(store.add(fileCopy({slow})));
        REQUIRE(store.add(fileCopy({gone})));
    });
    test.open();
    REQUIRE(eventually([&] { return test.label("fileState").startsWith(u"✓"); }));
    files.remove("gone.txt");
    test.click("openFile");
    CHECK(fails(test, "Файл не найден"));
    CHECK(eventually([&] { return test.label("fileState") == u"Файл не найден"; })); // the preview says so too
    choose(test, 1);
    test.click("openFile");
    test.click("openFile"); // while it is looked up, further presses do nothing
    CHECK(fails(test, "Файл не отвечает"));
    QTest::qWait(900);
    CHECK(desktop.opened().isEmpty());
}

TEST_CASE("Closed window opens nothing")
{
    const Desktop desktop;
    const Files files;
    WindowTest test;
    test.outside.examine = [](const QByteArray& path) {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        return examineFile(path);
    };
    prepare(test.file, [&](HistoryStore& store) { REQUIRE(store.add(fileCopy({files.made("a.txt")}))); });
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    test.click("openFile");
    test.window->close();
    QTest::qWait(600);
    CHECK(desktop.opened().isEmpty());
    test.window->showFresh();
    REQUIRE(test.settled());
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    test.click("openFile"); // it works again
    CHECK(eventually([&] { return desktop.opened().size() == 1; }));
}

TEST_CASE("Answer on its way to a closed window opens nothing")
{
    const Desktop desktop;
    const Files files;
    WindowTest test;
    std::atomic<bool> isExamined = false;
    test.outside.examine = [&](const QByteArray& path) {
        const Examined examined = examineFile(path);
        isExamined = true;
        return examined;
    };
    prepare(test.file, [&](HistoryStore& store) { REQUIRE(store.add(fileCopy({files.made("a.txt")}))); });
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    test.click("openFile");
    // The window's thread does nothing meanwhile, so the answer waits for it.
    while (!isExamined)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    test.window->close();
    QTest::qWait(500);
    CHECK(desktop.opened().isEmpty());
}

TEST_CASE("Link changed after the check opens the examined file")
{
    const Desktop desktop;
    const Files files;
    files.write("good.txt", "text");
    files.write("bad.desktop", "[Desktop Entry]\n");
    REQUIRE(QFile::link(files.path("good.txt"), files.path("link.txt")));
    WindowTest test;
    test.outside.examine = [link = files.path("link.txt"), bad = files.path("bad.desktop")](const QByteArray& path) {
        const Examined examined = examineFile(path);
        QFile::remove(link);
        QFile::link(bad, link);
        return examined;
    };
    prepare(test.file, [&](HistoryStore& store) { REQUIRE(store.add(fileCopy({files.details("link.txt")}))); });
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    test.click("openFile");
    REQUIRE(eventually([&] { return !desktop.opened().isEmpty(); }));
    CHECK(desktop.opened() == QList<QByteArray>{QFile::encodeName(files.path("good.txt"))});
}

TEST_CASE("Desktop without xdg-open")
{
    const Desktop desktop;
    const Files files;
    WindowTest test;
    prepare(test.file, [&](HistoryStore& store) { REQUIRE(store.add(fileCopy({files.made("a.txt")}))); });
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    qputenv("PATH", "/nonexistent");
    test.click("openFile");
    CHECK(fails(test, "Не удалось открыть: в системе нет xdg-open"));
}

TEST_CASE("File is shown in its folder")
{
    const Desktop desktop;
    const Files files;
    const FileDetails here = files.made("here/a b.txt"), gone = files.made("there/gone.txt"), lost = files.made("lost/x.txt");
    files.remove("there/gone.txt");
    REQUIRE(QDir(files.path("lost")).removeRecursively());
    WindowTest test;
    prepare(test.file, [&](HistoryStore& store) {
        for (const FileDetails& file : {lost, gone, here})
            REQUIRE(store.add(fileCopy({file})));
    });
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    {
        const FileManager manager;
        test.click("showFile");
        CHECK(eventually([&] { return !manager.shown.isEmpty(); }));
        CHECK(manager.shown == QStringList{QString::fromLatin1(here.uri)});
        QTest::qWait(100);
        CHECK(desktop.opened().isEmpty());
    }
    test.click("showFile");
    CHECK(eventually([&] { return desktop.opened() == QList<QByteArray>{QFile::encodeName(files.path("here"))}; }));
    choose(test, 1);
    test.click("showFile");
    CHECK(eventually([&] { return desktop.opened().size() == 2 && desktop.opened()[1] == QFile::encodeName(files.path("there")); }));
    CHECK_FALSE(test.child("changeFailed")->isVisible());
    choose(test, 2);
    test.click("showFile");
    CHECK(fails(test, "Папка не найдена"));
    CHECK(desktop.opened().size() == 2);
}

TEST_CASE("File manager that fails or does not answer")
{
    const Desktop desktop;
    const Files files;
    WindowTest test;
    test.outside.fileManagerMs = 300;
    prepare(test.file, [&](HistoryStore& store) { REQUIRE(store.add(fileCopy({files.made("a.txt")}))); });
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    {
        const FileManager manager(FileManager::Answer::None);
        test.click("showFile");
        CHECK(fails(test, "Файловый менеджер не ответил"));
        CHECK(desktop.opened().isEmpty());
    }
    const FileManager manager(FileManager::Answer::Error);
    test.click("showFile");
    CHECK(eventually([&] { return desktop.opened() == QList<QByteArray>{QFile::encodeName(files.path())}; }));
    CHECK(eventually([&] { return !test.child("changeFailed")->isVisible(); }));
}

TEST_CASE("Files that cannot be checked are shown unchecked")
{
    const Desktop desktop;
    WindowTest test;
    test.outside.lookUp = [](const QByteArray&) { return FileFacts(); };
    const QByteArray local = "file:///server/a%20b.txt", remote = "smb://server/share/%D0%B0.txt";
    prepare(test.file, [&](HistoryStore& store) {
        REQUIRE(store.add(fileCopy({{local, {}, {}, {}}})));
        REQUIRE(store.add(fileCopy({{remote, {}, {}, {}}})));
    });
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    for (const QByteArray& address : {remote, local}) {
        test.click("showFile");
        CHECK(fails(test, "Файловый менеджер не ответил"));
        {
            const FileManager manager;
            test.click("showFile");
            CHECK(eventually([&] { return manager.shown == QStringList{QString::fromLatin1(address)}; }));
            CHECK(eventually([&] { return !test.child("changeFailed")->isVisible(); }));
        }
        choose(test, 1);
    }
    CHECK(desktop.opened().isEmpty());
}

TEST_CASE("Paths are copied as text")
{
    WindowTest test;
    QList<FileDetails> all;
    QByteArrayList expected;
    for (int i = 1; i <= 250; ++i) {
        const QByteArray name = "/home/u/Папка с пробелом/" + QByteArray::number(i) + " %.txt";
        all << FileDetails{"file://" + name.toPercentEncoding("/"), false, 1, 1};
        expected << name;
    }
    all << FileDetails{"file:///home/u/folder/", true, {}, 1} << FileDetails{"smb://server/share/%D0%B0.txt", {}, {}, {}};
    expected << "/home/u/folder/" << "smb://server/share/%D0%B0.txt";
    prepare(test.file, [&](HistoryStore& store) {
        // A path that would be more than one line, or that is no text, is given as its address.
        REQUIRE(store.add(fileCopy({{"file:///a%0Arm%20-r", false, 1, 1}, {"file:///%FF", false, 1, 1}, {"file:///%C2%85", false, 1, 1}, {"file:///ok", false, 1, 1}})));
        REQUIRE(store.add(fileCopy(all)));
    });
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    CHECK(test.child("copyPath")->property("text").toString() == u"Копировать пути");
    test.click("copyPath");
    REQUIRE(eventually([&] { return test.child("copied")->isVisible(); }));
    const auto found = pasted();
    CHECK(found.value("text/plain").split('\n') == expected);
    CHECK(found.value("application/x-clip-entry") == "1");
    CHECK_FALSE(found.contains("text/uri-list"));
    CHECK(test.list().rowCount() == 2);
    choose(test, 1);
    test.click("copyPath");
    CHECK(eventually([&] { return pasted().value("text/plain") == "file:///a%0Arm%20-r\nfile:///%FF\nfile:///%C2%85\n/ok"; }));
}

TEST_CASE("Actions by type")
{
    const Desktop desktop;
    const Files files;
    const QList<FileDetails> three{files.made("a.txt"), files.made("b.txt"), files.made("c.txt")};
    WindowTest test;
    prepare(test.file, [&](HistoryStore& store) {
        REQUIRE(store.add(fileCopy(three)));
        REQUIRE(store.add(fileCopy({three[0]})));
        REQUIRE(store.add(pictureCopy(pngOf({30, 20}), {30, 20})));
        REQUIRE(store.add(textCopy("text")));
    });
    test.open();
    test.window->resize(test.window->minimumSize()); // also there everything can be reached
    const QStringList expected[] = {{"copy"}, {"copy", "savePicture"}, {"copy", "copyPath", "openFile", "showFile"}, {"copy", "copyPath", "openFile", "showFile"}};
    for (int row = 0; row < 4; ++row) {
        choose(test, row);
        INFO(row);
        QStringList shown;
        for (const char* name : {"copy", "copyPlain", "savePicture", "copyPath", "openFile", "showFile"}) {
            const auto* button = test.child(name);
            if (button->isVisible()) {
                shown << name;
                CHECK(button->visibleRegion().boundingRect().size() == button->size());
            }
        }
        CHECK(shown == expected[row]);
        test.search()->setFocus();
        QStringList reached;
        for (int i = 0; i < 40; ++i) {
            test.press(Qt::Key_Tab);
            if (QApplication::focusWidget() == test.search())
                break;
            reached << QApplication::focusWidget()->objectName();
        }
        for (const QString& name : shown)
            CHECK(reached.count(name) == 1);
        CHECK(reached.count("fileList") == (row == 3 ? 1 : 0));
    }
    auto* list = test.child<FileList>("fileList");
    list->setFocus();
    test.press(Qt::Key_Down);
    test.press(Qt::Key_Down);
    while (QApplication::focusWidget()->objectName() != u"openFile")
        test.press(Qt::Key_Tab);
    test.press(Qt::Key_Return);
    CHECK(eventually([&] { return desktop.opened() == QList<QByteArray>{QFile::encodeName(files.path("c.txt"))}; }));
}

#include "file_actions_test.moc"
