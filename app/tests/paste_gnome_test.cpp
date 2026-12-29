#include "clipboard.hpp"
#include "helpers.hpp"
#include "hotkeys.hpp"
#include "offered_entry.hpp"
#include "paste.hpp"
#include "paste_gnome.hpp"
#include "printing.hpp"
#include "settings.hpp"
#include "settings_file.hpp"
#include "service_fixture.hpp"

#include <QDBusConnectionInterface>
#include <QDBusMetaType>
#include <QDBusUnixFileDescriptor>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTemporaryFile>

#include <cstdio>

#include <unistd.h>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

const QString clipName = QStringLiteral("org.clip.Clip");

class PlayedPortal : public QObject, protected QDBusContext {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.FileTransfer")
public:
    QString failing; // the function that does not work
    int files = 0;
public slots:
    QString StartTransfer(const QVariantMap&)
    {
        fail("StartTransfer");
        return "42";
    }
    void AddFiles(const QString& key, const QList<QDBusUnixFileDescriptor>& added, const QVariantMap&)
    {
        fail("AddFiles");
        files += key == "42" ? static_cast<int>(added.size()) : 0;
    }

private:
    void fail(const QString& name)
    {
        if (failing == name)
            sendErrorReply(QDBusError::Failed, name);
    }
};

// The extension's end of the connection.
class PlayedShell : public QObject, protected QDBusContext {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.clip.Desktop1")
public:
    explicit PlayedShell(const QString& runtime)
        : m_connection(QDBusConnection::connectToPeer("unix:path=" + runtime + "/clip/window.sock", "played-shell"))
    {
        REQUIRE(m_connection.isConnected());
        REQUIRE(m_connection.registerObject("/org/clip/Desktop", this, QDBusConnection::ExportScriptableInvokables));
        tell("Hello", {uint{1}, "played"});
    }
    ~PlayedShell() { end(); }
    void end()
    {
        QDBusConnection::disconnectFromPeer("played-shell");
        m_connection = QDBusConnection("none"); // else it would stay open
    }

    void tell(const QString& method, const QVariantList& values)
    {
        QDBusMessage call = QDBusMessage::createMethodCall({}, "/org/clip/Window", "org.clip.Window1", method);
        call.setArguments(values);
        m_connection.asyncCall(call);
    }
    void active(const ShellWindow& window) { tell("Active", {QVariant::fromValue(window)}); }
    void gone(quint64 number) { tell("Gone", {number}); }
    void press(const ShellWindow& window) { tell("Pressed", {"quick", QVariant::fromValue(window)}); }

    void answer(const QString& word, qint64 pressedAt = 0) { m_connection.send(m_call.createReply(QVariantList{word, pressedAt})); }
    void fail() { m_connection.send(m_call.createErrorReply(QDBusError::Failed, "failed")); }

    QStringList asked; // "paste 7 ctrl-v", "cancel", "active"
    QList<uint> leftMs;
    std::optional<ShellWindow> activeNow; // else it does not answer

    Q_SCRIPTABLE void Paste(qulonglong window, const QString& keys, uint ms)
    {
        asked << QStringLiteral("paste %1 %2").arg(window).arg(keys);
        leftMs << ms;
        setDelayedReply(true);
        m_call = message();
    }
    int grabs = 0, refusedGrabs = 0; // the first ones of them
    bool isFirstGrabLost = false;
    Q_SCRIPTABLE QStringList Grab(const QList<clip::app::GnomeDesktop::Combination>&)
    {
        if (++grabs == 1 && isFirstGrabLost)
            setDelayedReply(true); // and none comes
        else if (grabs <= refusedGrabs)
            sendErrorReply(QDBusError::Failed, "failed");
        return {"quick", "history"};
    }
    Q_SCRIPTABLE void Cancel() { asked << "cancel"; }
    Q_SCRIPTABLE clip::app::ShellWindow ActiveWindow()
    {
        asked << "active";
        if (!activeNow)
            setDelayedReply(true);
        return activeNow.value_or(ShellWindow());
    }

private:
    QDBusConnection m_connection;
    QDBusMessage m_call; // the last one of Paste
};

recorder::DesktopEntries installed()
{
    const QTemporaryDir folder;
    const auto add = [&](const QString& id, const QByteArray& name) {
        QFile file(folder.filePath(id + ".desktop"));
        REQUIRE(file.open(QIODevice::WriteOnly));
        file.write("[Desktop Entry]\nType=Application\nName=" + name + "\n");
    };
    add("org.example.Editor", "Editor");
    add("org.example.Other", "Other");
    return recorder::DesktopEntries::read({folder.path()}, {"en"});
}

ShellWindow windowOf(quint64 number, const QString& program) { return {number, 42, program, "a name", program, false, false}; }
const ShellWindow editor = windowOf(7, "org.example.Editor"), other = windowOf(8, "org.example.Other"), refused = windowOf(9, "gcr-prompter");
const Target target{"7", "org.example.Editor", "org.example.Editor", "Editor", 42};

class GnomeTest {
public:
    explicit GnomeTest(bool isConnected = true, const Desktop& ask = {}) : m_before(qgetenv("XDG_RUNTIME_DIR"))
    {
        qputenv("XDG_RUNTIME_DIR", m_runtime.path().toUtf8());
        REQUIRE(names()->registerService(clipName).value() == QDBusConnectionInterface::ServiceRegistered);
        REQUIRE(gnome.listen());
        desktop = std::make_unique<PasteGnome>(gnome, [this] { return areProgramsKnown ? &m_entries : nullptr; }, PasteGnome::Timings{500, 300}, ask);
        QObject::connect(desktop.get(), &PasteDesktop::changed, desktop.get(), [this] { ++changes; });
        if (isConnected)
            connectShell();
    }
    ~GnomeTest()
    {
        desktop.reset();
        gnome.stop();
        names()->unregisterService(clipName);
        qputenv("XDG_RUNTIME_DIR", m_before);
    }
    void connectShell()
    {
        shell = std::make_unique<PlayedShell>(m_runtime.path());
        REQUIRE(eventually([&] { return gnome.isConnected(); }));
    }
    // What becomes of a paste; more than one answer is a fault.
    void send(int ms = 3'000, PasteKeys keys = PasteKeys::CtrlV)
    {
        desktop->send(target, keys, QDeadlineTimer(ms, Qt::PreciseTimer), [this](const Sent& sent) { answers << sent; });
    }
    // Sends to this window and lets the extension have pressed the keys, unless the test goes on by itself.
    void sendTo(const ShellWindow& window, bool isAnswered = true)
    {
        shell->active(window);
        REQUIRE(eventually([&] { return desktop->active() && desktop->active()->window == QByteArray::number(window.number); }));
        answers.clear();
        shell->asked.clear();
        Target to = target;
        to.window = QByteArray::number(window.number);
        to.pid = window.pid;
        desktop->send(to, PasteKeys::CtrlV, QDeadlineTimer(3'000), [this](const Sent& sent) { answers << sent; });
        REQUIRE(eventually([&] { return shell->asked.size() == 1; }));
        if (!isAnswered)
            return;
        shell->answer("sent", monotonicNow());
        REQUIRE(endsAs(Sent::Result::Done));
    }
    // Somebody asks for the entry on the clipboard.
    ReaderIs reader()
    {
        REQUIRE(OfferedEntry::current());
        emit OfferedEntry::current()->asked(10, false);
        return desktop->reader();
    }
    [[nodiscard]] bool isAsked(const QStringList& expected) { return eventually([&] { return shell->asked == expected; }); }
    [[nodiscard]] bool endsAs(Sent::Result result, int ms = 5'000)
    {
        if (!eventually([&] { return !answers.isEmpty(); }, ms))
            return false;
        QTest::qWait(50);
        return answers.size() == 1 && answers.first().result == result;
    }

    static void offer(qint64 id)
    {
        auto entry = std::make_unique<OfferedEntry>(id);
        entry->setData("text/plain", "entry " + QByteArray::number(id));
        OfferedEntry::offer(std::move(entry));
        QCoreApplication::processEvents();
    }

    bool areProgramsKnown = true;
    int changes = 0;
    QList<Sent> answers;
    GnomeDesktop gnome;
    std::unique_ptr<PasteGnome> desktop;
    std::unique_ptr<PlayedShell> shell;

private:
    static QDBusConnectionInterface* names() { return QDBusConnection::sessionBus().interface(); }

    QTemporaryDir m_runtime;
    const QByteArray m_before;
    const recorder::DesktopEntries m_entries = installed();
};

// A program that opens a pipe when it is told to, as one does that wants the data of the clipboard.
class Reading {
public:
    Reading()
    {
        m_process.start(QStandardPaths::findExecutable("bash"), {"-c", "echo ready; read x; exec 5< <(sleep 5); echo done; read x"});
        next("ready");
    }
    ~Reading()
    {
        m_process.kill();
        m_process.waitForFinished();
    }
    void openPipe()
    {
        m_process.write("go\n");
        next("done");
    }
    ShellWindow window() const
    {
        ShellWindow result = editor;
        result.pid = static_cast<int>(m_process.processId());
        return result;
    }

private:
    void next(const QByteArray& line)
    {
        REQUIRE(eventually([&] { return m_process.canReadLine(); }));
        REQUIRE(m_process.readLine().trimmed() == line);
    }
    QProcess m_process;
};

ShellWindow hidden() // no such process, so its files cannot be read
{
    ShellWindow result = editor;
    result.pid = 0;
    return result;
}
ShellWindow onX11()
{
    ShellWindow result = editor;
    result.isX11 = true;
    return result;
}

QByteArray windowOf(const std::optional<Target>& found) { return found ? found->window : QByteArray("none"); }

} // namespace

TEST_CASE("Slow look before the keys counts among the three seconds")
{
    qputenv("CLIP_TEST_TIMES", "target-pipes-before=200");
    GnomeTest test;
    qunsetenv("CLIP_TEST_TIMES");
    GnomeTest::offer(1);
    SECTION("there is time left")
    {
        test.send();
        REQUIRE(test.isAsked({"paste 7 ctrl-v"}));
        CHECK(test.shell->leftMs.first() <= 2'800);
    }
    SECTION("the time is over")
    {
        test.send(150);
        CHECK(test.endsAs(Sent::Result::NotSent));
        CHECK(test.shell->asked.isEmpty());
    }
}

TEST_CASE("Windows that the extension reports")
{
    GnomeTest test;
    const auto are = [&](const QByteArray& active, const QByteArray& lastUsed) {
        const bool isSo = eventually([&] { return windowOf(test.desktop->active()) == active && windowOf(test.desktop->lastUsed()) == lastUsed; }, 1'000);
        INFO("active " << windowOf(test.desktop->active()).toStdString() << ", last used " << windowOf(test.desktop->lastUsed()).toStdString());
        CHECK(isSo);
    };
    ShellWindow own = windowOf(10, "org.clip.Clip");
    own.pid = static_cast<int>(QCoreApplication::applicationPid());

    are("none", "none");
    test.shell->active(editor);
    are("7", "7");
    CHECK(test.desktop->active()->name == u"Editor");
    CHECK(test.desktop->active()->program == u"org.example.Editor");
    CHECK(test.desktop->active()->pid == 42);
    CHECK(test.desktop->active()->canPaste);
    test.shell->active(own);
    are("none", "7");
    test.shell->active(refused);
    are("none", "7");
    test.shell->active({}); // no window
    are("none", "7");
    test.shell->active(other);
    are("8", "8");
    test.shell->active(own);
    are("none", "8");
    const int before = test.changes;
    test.shell->gone(8);
    are("none", "none"); // and not the one before it
    CHECK(test.changes > before);
    test.shell->active(editor);
    are("7", "7");
    test.shell->gone(7);
    are("none", "none");

    // Before the programs are known.
    test.areProgramsKnown = false;
    for (const ShellWindow& window : {other, editor, refused, own})
        test.shell->active(window);
    QTest::qWait(200);
    CHECK(test.desktop->access() == PasteDesktop::Access::Pending);
    are("none", "none");
    test.areProgramsKnown = true;
    test.desktop->programsKnown();
    are("none", "7");

    test.shell->end();
    are("none", "none");
}

TEST_CASE("Active window is asked for")
{
    GnomeTest test;
    QByteArrayList found;
    const auto ask = [&] { test.desktop->askActive([&](const std::optional<Target>& window) { found << windowOf(window); }); };
    // The window that the hotkey brings along counts, whatever was reported before.
    test.shell->active(other);
    QObject::connect(&test.gnome, &GnomeDesktop::pressed, test.desktop.get(), ask);
    test.shell->press(editor);
    REQUIRE(eventually([&] { return found.size() == 1; }));
    test.shell->press(refused);
    REQUIRE(eventually([&] { return found.size() == 2; }));
    CHECK(found == QByteArrayList{"7", "none"});
    CHECK(test.shell->asked.isEmpty());
    // Else the extension is asked.
    test.shell->activeNow = editor;
    ask();
    REQUIRE(eventually([&] { return found.size() == 3; }));
    test.shell->activeNow = ShellWindow();
    ask();
    REQUIRE(eventually([&] { return found.size() == 4; }));
    CHECK(found.sliced(2) == QByteArrayList{"7", "none"});
    test.shell->activeNow.reset(); // it does not answer
    ask();
    CHECK(found.size() == 4);
    CHECK(eventually([&] { return found.size() == 5; }, 1'000));
    CHECK(found.last() == "none");
    test.shell->end();
    REQUIRE(eventually([&] { return !test.gnome.isConnected(); }));
    ask();
    CHECK(eventually([&] { return found.size() == 6; }, 100));
    CHECK(found.last() == "none");
}

TEST_CASE("Extension is waited for after the start")
{
    GnomeTest test(false);
    CHECK(test.desktop->access() == PasteDesktop::Access::Pending);
    CHECK(eventually([&] { return test.desktop->access() == PasteDesktop::Access::None; }, 1'000));
    CHECK(test.changes == 1);
    test.connectShell();
    CHECK(eventually([&] { return test.desktop->access() == PasteDesktop::Access::Ready; }, 1'000));
    test.shell->end();
    CHECK(eventually([&] { return test.desktop->access() == PasteDesktop::Access::None; }, 1'000));
}

TEST_CASE("Answers of the extension")
{
    using Result = Sent::Result;
    GnomeTest test;
    GnomeTest::offer(1);
    for (const auto& [word, result] : {std::pair("sent", Result::Done), std::pair("clipboard", Result::ClipboardLost), std::pair("taken", Result::KeyTaken), std::pair("unsure", Result::Unsure),
                                       std::pair("refused", Result::NotSent), std::pair("gone", Result::NotSent), std::pair("mode", Result::NotSent),
                                       std::pair("not-active", Result::NotSent), std::pair("keys-down", Result::NotSent), std::pair("late", Result::NotSent),
                                       std::pair("lost", Result::NotSent), std::pair("busy", Result::NotSent), std::pair("cancelled", Result::NotSent),
                                       std::pair("failed", Result::NotSent), std::pair("unheard-of", Result::NotSent)}) {
        INFO(word);
        test.answers.clear();
        test.shell->asked.clear();
        test.send();
        REQUIRE(test.isAsked({"paste 7 ctrl-v"}));
        test.shell->answer(word, 123);
        CHECK(test.endsAs(result));
        CHECK(test.answers.value(0).pressedAt == 123);
    }
    for (const auto& [keys, word] : {std::pair(PasteKeys::CtrlShiftV, "ctrl-shift-v"), std::pair(PasteKeys::CtrlShiftInsert, "ctrl-shift-insert")}) {
        test.shell->asked.clear();
        test.send(3'000, keys);
        REQUIRE(test.isAsked({QStringLiteral("paste 7 ") + word}));
        test.answers.clear();
        test.shell->answer("sent");
        REQUIRE(test.endsAs(Result::Done));
    }
    test.send();
    REQUIRE(eventually([&] { return test.shell->asked.size() == 2; }));
    test.desktop->cancel();
    REQUIRE(eventually([&] { return test.shell->asked.contains("cancel"); }));

    // An error, no answer, and no connection any more.
    test.answers.clear();
    test.send();
    REQUIRE(eventually([&] { return test.shell->asked.last().startsWith("paste"); }));
    test.shell->fail();
    CHECK(test.endsAs(Result::NotSent));
    test.answers.clear();
    test.send(200);
    CHECK(test.endsAs(Result::NotSent, 3'000));
    CHECK(test.shell->leftMs.last() <= 200);
    test.answers.clear();
    test.shell->asked.clear();
    test.send();
    REQUIRE(test.isAsked({"paste 7 ctrl-v"}));
    test.shell->end();
    CHECK(test.endsAs(Result::NotSent, 3'000));
    test.answers.clear();
    test.send();
    CHECK(test.endsAs(Result::NotSent));
}

TEST_CASE("New entry not yet known to GNOME")
{
    std::function<void()> confirm;
    GnomeTest test(true, {[&](std::function<void()> answered) { confirm = std::move(answered); return true; }, 500});
    GnomeTest::offer(1);
    GnomeTest::offer(2);
    SECTION("it is confirmed late")
    {
        test.send();
        QTest::qWait(300);
        CHECK(test.shell->asked.isEmpty());
        confirm();
        REQUIRE(test.isAsked({"paste 7 ctrl-v"}));
        CHECK(test.shell->leftMs.first() <= 2'700);
        test.shell->answer("sent", 5);
        CHECK(test.endsAs(Sent::Result::Done));
        CHECK(pasted().value("text/plain") == "entry 2");
    }
    SECTION("it is refused")
    {
        test.send();
        const OtherCopy copy("somebody else's");
        REQUIRE(eventually([] { return OfferedEntry::current() == nullptr; }));
        confirm();
        CHECK(test.endsAs(Sent::Result::ClipboardLost));
        CHECK(test.shell->asked.isEmpty());
    }
    SECTION("another entry of Clip has taken its place")
    {
        test.send();
        GnomeTest::offer(3);
        confirm();
        CHECK(test.endsAs(Sent::Result::ClipboardLost));
        CHECK(test.shell->asked.isEmpty());
    }
    SECTION("no answer")
    {
        test.send();
        CHECK(test.endsAs(Sent::Result::NotSent, 1'000));
        confirm(); // too late
        QTest::qWait(100);
        CHECK(test.answers.size() == 1);
        CHECK(test.shell->asked.isEmpty());
    }
}

TEST_CASE("Too late for the keys on GNOME")
{
    GnomeTest test;
    GnomeTest::offer(1);
    SECTION("the entry is ready after 3.5 seconds")
    {
        Paste paste(*test.desktop);
        QList<Outcome> outcomes;
        QObject::connect(&paste, &Paste::finished, &paste, [&](Outcome outcome) { outcomes << outcome; });
        paste.begin({target}, [] { return true; });
        QTest::qWait(3'500);
        paste.copied();
        CHECK(outcomes == QList<Outcome>{Outcome::NotSent});
        CHECK(pasteWords(Outcome::NotSent, EntryType::Text, PasteKeys::CtrlV, Wording(Language::Russian)) == u"Скопировано. Нажмите Ctrl+V");
    }
    SECTION("the time ends while GNOME is asked")
    {
        test.send(0);
        CHECK(test.endsAs(Sent::Result::NotSent));
    }
    QTest::qWait(100);
    CHECK(test.shell->asked.isEmpty());
}

TEST_CASE("Second choice at every step on GNOME")
{
    std::function<void()> confirm;
    GnomeTest test(true, {[&](std::function<void()> answered) { confirm = std::move(answered); return true; }, 500});
    GnomeTest::offer(1);
    bool isFirstTold = false;
    const auto first = [&] { test.desktop->send(target, PasteKeys::CtrlV, QDeadlineTimer(3'000), [&](const Sent&) { isFirstTold = true; }); };
    QStringList before;
    SECTION("while GNOME is asked")
    {
        first();
        const auto confirmFirst = confirm;
        test.send();
        confirmFirst();
        QTest::qWait(100);
        CHECK(test.shell->asked.isEmpty());
    }
    SECTION("while the extension pastes")
    {
        first();
        confirm();
        before = {"paste 7 ctrl-v"};
        REQUIRE(test.isAsked(before));
        test.send();
        before << "cancel";
        REQUIRE(test.isAsked(before));
        test.shell->answer("cancelled");
        QTest::qWait(100);
    }
    CHECK(test.answers.isEmpty());
    confirm();
    REQUIRE(test.isAsked(before + QStringList{"paste 7 ctrl-v"}));
    test.shell->answer("sent", 5);
    CHECK(test.endsAs(Sent::Result::Done));
    CHECK_FALSE(isFirstTold);
}

// A program without a desktop entry can use the title of its window as its window class.
TEST_CASE("Window class that is a title on GNOME")
{
    GnomeTest test;
    const QString title = QStringLiteral("Secret title 1");
    ShellWindow window = hidden();
    window.program = window.name = {};
    window.windowClass = title;
    test.shell->active(window);
    REQUIRE(eventually([&] { return windowOf(test.desktop->active()) == "7"; }));
    const Target found = *test.desktop->active();
    CHECK(found.name.isEmpty());
    CHECK(found.program.isEmpty());
    CHECK(found.windowClass.isEmpty());
    CHECK(found.canPaste);
    CHECK(found.keys == PasteKeys::CtrlV);

    // Nor is it in the log.
    QTemporaryFile log;
    REQUIRE(log.open());
    std::fflush(stderr);
    const int before = dup(STDERR_FILENO);
    REQUIRE(dup2(log.handle(), STDERR_FILENO) >= 0);
    qputenv("CLIP_TEST_TIMES", "log=1");
    GnomeTest::offer(1);
    test.sendTo(window);
    const ReaderIs reader = test.reader();
    qunsetenv("CLIP_TEST_TIMES");
    std::fflush(stderr);
    dup2(before, STDERR_FILENO);
    close(before);
    CHECK(reader == ReaderIs::Unproved);
    log.seek(0);
    const QByteArray said = log.readAll();
    CHECK(said.contains("its open files cannot be read"));
    CHECK_FALSE(said.contains(title.toUtf8()));

    // The class of an installed program names it.
    window.windowClass = "org.example.Editor";
    test.shell->active(window);
    CHECK(eventually([&] { return test.desktop->active() && test.desktop->active()->name == u"Editor"; }));
}

TEST_CASE("Who has asked for the data on GNOME")
{
    GnomeTest test;
    GnomeTest::offer(1);
    CHECK(test.reader() == ReaderIs::Other); // nothing has been pasted
    Reading program;
    test.sendTo(program.window());
    CHECK(test.reader() == ReaderIs::Other);
    program.openPipe();
    CHECK(test.reader() == ReaderIs::Target);
    // Another window has the keyboard by now. The pipe proves the paste all the same: the extension has said that the keys went there.
    test.shell->active(other);
    REQUIRE(eventually([&] { return windowOf(test.desktop->active()) == "8"; }));
    CHECK(test.reader() == ReaderIs::Target);

    test.sendTo(hidden());
    CHECK(test.reader() == ReaderIs::Unproved);
    test.shell->active(other); // so that the next one is not taken for the one before
    REQUIRE(eventually([&] { return windowOf(test.desktop->active()) == "8"; }));
    test.sendTo(onX11());
    CHECK(test.reader() == ReaderIs::Unproved);
    CHECK_FALSE(test.desktop->hasLeftTarget());
    test.shell->active(other);
    REQUIRE(eventually([&] { return windowOf(test.desktop->active()) == "8"; }));
    CHECK(test.reader() == ReaderIs::Unproved); // it can have been on its way
    CHECK(test.desktop->hasLeftTarget());
    test.shell->active(onX11());
    REQUIRE(eventually([&] { return windowOf(test.desktop->active()) == "7"; }));
    CHECK(test.desktop->hasLeftTarget()); // it was away
    test.desktop->cancel();
    CHECK(test.reader() == ReaderIs::Other);
    CHECK_FALSE(test.desktop->hasLeftTarget());

    // Before the target gets the keyboard for the paste others have it: none, and Clip.
    test.sendTo(editor);
    CHECK_FALSE(test.desktop->hasLeftTarget());
    test.shell->active({});
    CHECK(eventually([&] { return test.desktop->hasLeftTarget(); }));
}

// Qt 6.12 offers this format by itself beside files and asks for it instead of the list. When it cannot redeem the answer,
// 6.12.1 takes the answer itself for the list, and later ones ask for the list.
TEST_CASE("List of files and the portal for files")
{
    const QString ofPortal = "application/vnd.portal.filetransfer", path = "/org/freedesktop/portal/documents";
    const QTemporaryDir folder;
    QByteArray list;
    for (int i = 0; i < 20; ++i) { // the portal takes no more than 16 at once
        QFile file(folder.filePath(QString::number(i)));
        REQUIRE(file.open(QIODevice::WriteOnly));
        list += QUrl::fromLocalFile(file.fileName()).toEncoded() + "\r\n";
    }
    list += "file:///tmp/is/gone\r\n";
    const auto offered = std::make_unique<OfferedEntry>(1);
    offered->setData("text/uri-list", list);
    QList<qint64> asked;
    QObject::connect(offered.get(), &OfferedEntry::asked, offered.get(), [&](qint64 bytes) { asked << bytes; });
    const auto answersWithList = [&] {
        asked.clear();
        CHECK(offered->data(ofPortal) == list);
        CHECK(offered->data("text/uri-list") == list);
        CHECK(asked == QList<qint64>(2, list.size()));
    };
    answersWithList();

    QDBusConnection bus = QDBusConnection::sessionBus();
    PlayedPortal portal;
    REQUIRE(bus.registerService("org.freedesktop.portal.Documents")); // by the connection itself, else its own call would wait for itself
    answersWithList(); // the portal has the name and nothing behind it
    REQUIRE(bus.registerObject(path, &portal, QDBusConnection::ExportAllSlots));
    for (const char* failing : {"StartTransfer", "AddFiles"}) {
        portal.failing = failing;
        answersWithList();
    }
    portal.failing.clear();
    portal.files = 0;
    asked.clear();
    CHECK(offered->data(ofPortal) == "42");
    CHECK(portal.files == 20);
    CHECK(asked == QList<qint64>{2});
    bus.unregisterObject(path);
    bus.unregisterService("org.freedesktop.portal.Documents");

    // Who gets nothing has not got the entry.
    asked.clear();
    CHECK(offered->data("text/html").isEmpty());
    CHECK(asked.isEmpty());
    const auto text = std::make_unique<OfferedEntry>(2);
    text->setData("text/plain", "words");
    QObject::connect(text.get(), &OfferedEntry::asked, text.get(), [&](qint64 bytes) { asked << bytes; });
    CHECK(text->data(ofPortal).isEmpty());
    CHECK(asked.isEmpty());
}

TEST_CASE("Proof by the time on GNOME")
{
    constexpr qint64 ms = 1'000;
    GnomeTest test;
    const auto proves = [&](qint64 askedMs, qint64 pressedMs = 0) { // after the keys, and those after the offering
        const qint64 pressedAt = monotonicNow() + pressedMs * ms;
        return test.desktop->isProvedByTime(pressedAt + askedMs * ms, pressedAt);
    };
    GnomeTest::offer(1);
    CHECK_FALSE(proves(10)); // nothing has been observed in this login
    SECTION("nobody reads late")
    {
        QTest::qWait(1'050);
        GnomeTest::offer(2);
        const ShellWindow window = GENERATE(hidden(), onX11());
        test.sendTo(window);
        CHECK(test.reader() == ReaderIs::Unproved);
        GnomeTest::offer(3);
        CHECK(proves(10));
        CHECK(proves(150));
        CHECK_FALSE(proves(151));
        CHECK(proves(10, 800));
        CHECK_FALSE(proves(10, 900)); // so late nothing is observed any more
        QTest::qWait(60);
        CHECK(test.reader() == ReaderIs::Unproved); // says nothing about others
        CHECK(proves(10));
    }
    SECTION("somebody reads late")
    {
        QTest::qWait(100);
        CHECK(test.reader() == ReaderIs::Other);
        QTest::qWait(1'000);
        GnomeTest::offer(2);
        CHECK_FALSE(proves(10));
        QTest::qWait(1'050);
        GnomeTest::offer(3);
        CHECK_FALSE(proves(10));
    }
    SECTION("the target reads late")
    {
        Reading program;
        test.sendTo(program.window());
        program.openPipe();
        QTest::qWait(60);
        CHECK(test.reader() == ReaderIs::Target);
        QTest::qWait(1'000);
        GnomeTest::offer(2);
        CHECK(proves(10));
    }
    SECTION("another program copies within the second")
    {
        const OtherCopy copy("somebody else's");
        REQUIRE(eventually([] { return OfferedEntry::current() == nullptr; }));
        QTest::qWait(1'050);
        GnomeTest::offer(2);
        CHECK_FALSE(proves(10));
    }
}

TEST_CASE("Connection breaks after the keys")
{
    GnomeTest test;
    GnomeTest::offer(1);
    Reading program;
    const bool isHidden = GENERATE(false, true);
    INFO(isHidden);
    test.sendTo(isHidden ? hidden() : program.window(), false);
    const auto breaks = [&] {
        test.shell->end();
        REQUIRE(eventually([&] { return !test.gnome.isConnected(); }));
    };
    const auto takes = [&] {
        program.openPipe();
        CHECK(test.reader() == (isHidden ? ReaderIs::Unproved : ReaderIs::Target));
    };
    const qint64 before = monotonicNow();
    SECTION("nobody has asked")
    {
        breaks();
        CHECK(test.answers.isEmpty());
        CHECK(test.endsAs(Sent::Result::NotSent, 1'500));
    }
    SECTION("the target has asked before")
    {
        takes();
        breaks();
        CHECK(test.endsAs(isHidden ? Sent::Result::NotSent : Sent::Result::Done, 1'500));
        CHECK(test.answers.value(0).pressedAt <= before);
    }
    SECTION("it asks afterwards")
    {
        breaks();
        takes();
        CHECK(test.endsAs(isHidden ? Sent::Result::NotSent : Sent::Result::Done, 1'500));
    }
    // The pipe proves the program and not the window, and nobody says any more which one got V.
    SECTION("another window of the program has the keyboard")
    {
        ShellWindow second = program.window();
        second.number = 11;
        test.shell->active(second);
        REQUIRE(eventually([&] { return windowOf(test.desktop->active()) == "11"; }));
        const bool isAskedBefore = GENERATE(true, false);
        INFO(isAskedBefore);
        if (isAskedBefore)
            takes();
        breaks();
        if (!isAskedBefore)
            takes();
        CHECK(test.endsAs(isHidden ? Sent::Result::NotSent : Sent::Result::Unsure, 1'500));
    }
}

TEST_CASE("Answer about the hotkeys is lost on GNOME")
{
    GnomeTest test;
    const SettingsFile file;
    Settings settings(file.path());
    QTest::qWait(50); // the signal that it is connected has come, so nothing else asks
    const auto works = [](const Hotkeys& hotkeys) { return hotkeys.state(Function::Quick).works == defaultHotkey(Function::Quick); };
    SECTION("it is asked for again")
    {
        test.shell->isFirstGrabLost = true;
        const auto hotkeys = makeGnomeHotkeys(test.gnome, settings, 10);
        CHECK(eventually([&] { return works(*hotkeys); }, 4'000));
        CHECK(test.shell->grabs == 2);
        hotkeys->askAgain(); // the answer is known
        QTest::qWait(100);
        CHECK(test.shell->grabs == 2);
    }
    SECTION("not for ever, and again when the user looks")
    {
        test.shell->refusedGrabs = 6;
        const auto hotkeys = makeGnomeHotkeys(test.gnome, settings, 10);
        CHECK(eventually([&] { return test.shell->grabs == 5; }));
        QTest::qWait(300);
        CHECK(test.shell->grabs == 5);
        CHECK_FALSE(works(*hotkeys));
        hotkeys->askAgain();
        CHECK(eventually([&] { return works(*hotkeys); }));
        CHECK(test.shell->grabs == 7);
    }
}

#include "paste_gnome_test.moc"
