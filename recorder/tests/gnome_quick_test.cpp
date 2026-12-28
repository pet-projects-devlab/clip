#include "gnome_desktop.hpp"
#include "gnome_shell.hpp"
#include "hotkeys.hpp"
#include "main_window.hpp"
#include "recording_fixture.hpp"
#include "running_clip.hpp"

#include <QDBusConnectionInterface>
#include <QFileInfo>
#include <QLabel>
#include <QLocalSocket>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

const QString clipName = QStringLiteral("org.clip.Clip");

QString windowSocket(const GnomeShell& shell) { return shell.runtime() + "/clip/window.sock"; }

const QString editor = QStringLiteral("org.example.Editor"); // has a desktop entry in gnome/tests/programs
const QString mainTitle = QStringLiteral("Clip"), quickTitle = QStringLiteral("Clip, quick paste — Clip");

enum Code : uint { Esc = 1, Tab = 15, E = 18, P = 25, Enter = 28, Ctrl = 29, A = 30, H = 35, L = 38, V = 47, B = 48, T = 20, Alt = 56, F4 = 62 };

// The user in front of GNOME Shell: presses keys and looks at the screen.
class User {
public:
    explicit User(const GnomeShell& shell) : m_shell(shell) {}

    void key(Code code, bool isDown) const { m_shell.ask("Key", {uint{code}, isDown}); }
    void press(const QList<Code>& codes) const // together
    {
        for (const Code code : codes)
            key(code, true);
        for (qsizetype i = codes.size(); i-- > 0;)
            key(codes[i], false);
    }
    void type(const QList<Code>& codes) const // one after the other
    {
        for (const Code code : codes)
            press({code});
    }
    void quick() const { press({Ctrl, Alt, V}); }
    void history() const { press({Ctrl, Alt, H}); }

    QString activeTitle() const { return m_shell.ask("ActiveTitle").value(0).toString(); }
    [[nodiscard]] bool sees(const QString& title, int ms = 5'000) const // with the keyboard
    {
        return eventually([&] { return activeTitle() == title; }, ms);
    }
    QRect frame(const QString& name) const { return rectOf(m_shell.ask("Frame", {name})); }
    QRect workArea(int monitor) const { return rectOf(m_shell.ask("WorkArea", {monitor})); }
    bool isThere(const QString& name) const { return !frame(name).isEmpty(); }
    [[nodiscard]] bool isGone(const QString& name) const { return eventually([&] { return !isThere(name); }); }
    QString clipboard() const { return m_shell.ask("ClipboardText").value(0).toString(); }
    int workspace() const { return m_shell.ask("Workspace").value(0).toInt(); }
    QStringList notifications() const { return m_shell.ask("Notifications").value(0).toStringList(); }
    void scene(const QString& name) const { m_shell.ask("Scene", {name}); }

    // Whether Ctrl+Alt+V and Ctrl+Alt+H are anybody's.
    [[nodiscard]] bool hasHotkeys(int ms = 5'000) const
    {
        return eventually([&] { return m_shell.ask("HasAction", {uint{V}}).value(0).toBool() && m_shell.ask("HasAction", {uint{H}}).value(0).toBool(); }, ms);
    }
    // Another extension asks for a combination.
    bool takes(const QString& accelerator) const { return m_shell.ask("Take", {accelerator}).value(0).toBool(); }

    void setLayout(const QString& name) const
    {
        REQUIRE(QProcess::execute("gsettings", {"set", "org.gnome.desktop.input-sources", "sources", "[('xkb','us'),('xkb','ru')]"}) == 0);
        REQUIRE(eventually([&] { return m_shell.ask("Layout", {name}).value(0).toBool(); }));
        QTest::qWait(300);
    }

private:
    static QRect rectOf(const QVariantList& answer)
    {
        const auto argument = answer.value(0).value<QDBusArgument>();
        QRect rect;
        argument >> rect;
        return rect;
    }

    const GnomeShell& m_shell;
};

// The real Clip in the session of this Shell, with some entries.
struct GnomeClip : RunningClip {
    explicit GnomeClip(const GnomeShell& shell, const QStringList& texts = {}, Program program = Real, const QStringList& more = {})
        : RunningClip(program, QStringList{"XDG_RUNTIME_DIR=" + shell.runtime()} + more)
    {
        for (const QString& text : texts)
            REQUIRE(records(text));
    }
    void command(const QStringList& arguments = {})
    {
        QProcess second;
        second.setProcessEnvironment(environment);
        second.start(clipProgram(), arguments);
        REQUIRE(eventually([&] { return second.state() == QProcess::NotRunning; }, 10'000));
        INFO(second.readAllStandardError().toStdString());
        CHECK(second.exitCode() == 0);
    }
};

bool saysReady(const User& user)
{
    return user.notifications().join('\n').contains("is ready");
}

} // namespace

TEST_CASE("Extension connects to Clip")
{
    const GnomeShell shell;
    REQUIRE(QDir(shell.runtime() + "/clip").removeRecursively());
    {
        GnomeDesktop second(shell.bus());
        CHECK_FALSE(second.listen()); // another one may have the name
        CHECK_FALSE(QFileInfo::exists(windowSocket(shell)));
    }
    QDBusConnectionInterface* const names = shell.bus().interface();
    for (int i = 0; i < 10; ++i) {
        INFO(i);
        REQUIRE(names->registerService(clipName).value() == QDBusConnectionInterface::ServiceRegistered);
        if (i % 2 == 1)
            QTest::qWait(100); // the extension is faster than the socket
        GnomeDesktop desktop(shell.bus());
        REQUIRE(desktop.listen());
        CHECK(eventually([&] { return desktop.isConnected(); }, 3'000));
        desktop.stop();
        CHECK_FALSE(desktop.isConnected());
        CHECK_FALSE(QFileInfo::exists(windowSocket(shell)));
        names->unregisterService(clipName);
    }

    REQUIRE(names->registerService(clipName).value() == QDBusConnectionInterface::ServiceRegistered);
    GnomeDesktop desktop(shell.bus());
    int begun = 0, ended = 0;
    QObject::connect(&desktop, &GnomeDesktop::connected, &desktop, [&] { ++begun; });
    QObject::connect(&desktop, &GnomeDesktop::disconnected, &desktop, [&] { ++ended; });
    REQUIRE(desktop.listen());
    REQUIRE(eventually([&] { return desktop.isConnected(); }, 3'000));

    QDBusMessage answer;
    desktop.call("Nothing", {}, 2'000, [&](const QDBusMessage& reply) { answer = reply; });
    CHECK(eventually([&] { return answer.type() != QDBusMessage::InvalidMessage; }));
    CHECK(answer.errorName() == "org.freedesktop.DBus.Error.UnknownMethod");
    CHECK(desktop.isConnected());

    // The Shell was started again, and the old connection has not ended yet.
    const QString name = "second-extension";
    QDBusConnection later = QDBusConnection::connectToPeer("unix:path=" + windowSocket(shell), name);
    REQUIRE(later.isConnected());
    QDBusMessage hello = QDBusMessage::createMethodCall({}, "/org/clip/Window", "org.clip.Window1", "Hello");
    hello.setArguments({GnomeDesktop::interfaceNumber, "test"});
    CHECK(later.call(hello, QDBus::BlockWithGui, 2'000).arguments().value(0).toUInt() == GnomeDesktop::interfaceNumber);
    CHECK(desktop.isConnected());
    // The extension, which has lost its connection, comes back and is the later one now.
    CHECK(eventually([&] { return begun == 3 && ended == 2; }));
    CHECK(eventually([&] { return !later.isConnected(); }));
    QDBusConnection::disconnectFromPeer(name);

    // One with another interface is not used.
    later = QDBusConnection::connectToPeer("unix:path=" + windowSocket(shell), name);
    hello.setArguments({GnomeDesktop::interfaceNumber + 1, "test"});
    CHECK(later.call(hello, QDBus::BlockWithGui, 2'000).type() == QDBusMessage::ReplyMessage);
    CHECK(eventually([&] { return ended == 3 && begun == 4; })); // the fourth is the extension, back again
    QDBusConnection::disconnectFromPeer(name);
    QTest::qWait(200);
    CHECK((ended == 3 && begun == 4));
    desktop.stop();
    CHECK(ended == 4);
    answer = {};
    desktop.call("Nothing", {}, 2'000, [&](const QDBusMessage& reply) { answer = reply; });
    CHECK(eventually([&] { return answer.type() == QDBusMessage::ErrorMessage; }));
    names->unregisterService(clipName);
}

TEST_CASE("Connection to the window is closed to others")
{
    const GnomeShell shell;
    QDBusConnectionInterface* const names = shell.bus().interface();
    const QString folder = shell.runtime() + "/clip";
    REQUIRE(QDir().mkpath(folder));
    REQUIRE(QFile::setPermissions(folder, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner | QFile::ReadOther | QFile::ExeOther));
    REQUIRE(names->registerService(clipName).value() == QDBusConnectionInterface::ServiceRegistered);
    GnomeDesktop desktop(shell.bus());
    REQUIRE(desktop.listen());
    const auto ofOthers = QFile::ReadGroup | QFile::WriteGroup | QFile::ExeGroup | QFile::ReadOther | QFile::WriteOther | QFile::ExeOther;
    CHECK((QFileInfo(folder).permissions() & ofOthers) == QFile::Permissions());
    for (const QByteArray method : {"ANONYMOUS 78", "EXTERNAL 3939393939"}) { // user 99999
        INFO(method.toStdString());
        QLocalSocket client;
        client.connectToServer(windowSocket(shell));
        REQUIRE(client.waitForConnected(2'000));
        client.write(QByteArray("\0", 1) + "AUTH " + method + "\r\n");
        client.write("BEGIN\r\n");
        CHECK(eventually([&] { return client.state() == QLocalSocket::UnconnectedState; }));
    }
    desktop.stop();
    names->unregisterService(clipName);
}

TEST_CASE("Hotkeys on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    GnomeWindow program(shell, editor);
    const GnomeClip clip(shell, {"alpha", "beta"});
    REQUIRE(user.hasHotkeys());
    for (const auto& [layout, letter] : {std::pair("us", "a"), std::pair("ru", "Cyrillic_ef")}) {
        INFO(layout);
        user.setLayout(layout);
        shell.activate(editor);
        user.press({A});
        REQUIRE(eventually([&] { return program.keys().value(program.keys().size() - 1) == letter; }));
        user.quick();
        REQUIRE(user.sees(quickTitle));
        user.press({Esc});
        REQUIRE(user.isGone(quickTitle));
        REQUIRE(user.sees(GnomeWindow::title));
        user.history();
        REQUIRE(user.sees(mainTitle));
        if (layout == QLatin1StringView("us")) {
            user.type({A, L, P});
            QTest::qWait(500);
            user.press({Enter});
            CHECK(eventually([&] { return user.clipboard() == "alpha"; }));
        }
        user.press({Alt, F4});
        REQUIRE(user.isGone(mainTitle));
    }
    // The letters above and nothing else, apart from modifiers and what is pasted.
    for (const QByteArray& key : program.keys()) {
        INFO(key.toStdString());
        CHECK((key == "a" || key == "Cyrillic_ef" || key.contains("Control") || key.contains("Alt") || key == "Ctrl+v"));
    }
    CHECK_FALSE(saysReady(user));
}

TEST_CASE("Hotkey held down on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    const GnomeWindow program(shell, editor);
    const GnomeClip clip(shell, {"alpha"});
    REQUIRE(user.hasHotkeys());
    for (const Code code : {Ctrl, Alt, V})
        user.key(code, true);
    REQUIRE(user.sees(quickTitle, 1'000));
    for (int i = 0; i < 40; ++i) {
        QTest::qWait(50);
        CHECK(user.activeTitle() == quickTitle);
    }
    for (const Code code : {V, Alt, Ctrl})
        user.key(code, false);
    QTest::qWait(300);
    CHECK(user.activeTitle() == quickTitle);
}

TEST_CASE("Hotkeys rest while GNOME asks something")
{
    const GnomeShell shell;
    const User user(shell);
    const GnomeWindow program(shell, editor);
    const GnomeClip clip(shell, {"alpha"});
    REQUIRE(user.hasHotkeys());
    for (const auto& [begin, end] : {std::pair("overview", "desktop"), std::pair("menu", "menu-off"), std::pair("dialog", "dialog-off")}) {
        INFO(begin);
        user.scene(begin);
        QTest::qWait(500);
        user.quick();
        user.history();
        QTest::qWait(500);
        CHECK_FALSE(user.isThere(quickTitle));
        CHECK_FALSE(user.isThere(mainTitle));
        user.scene(end);
        QTest::qWait(500);
    }
    shell.activate(editor);
    user.quick();
    CHECK(user.sees(quickTitle));
}

TEST_CASE("Hotkeys end with Clip on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    const auto becomesFree = [&] {
        const bool isFree = eventually([&] { return user.takes("<Control><Alt>v"); }, 1'000);
        shell.ask("GiveBack");
        return isFree;
    };
    {
        GnomeClip clip(shell, {}, RunningClip::Quitting);
        REQUIRE(user.hasHotkeys());
        clip.process.write("q");
        CHECK(eventually([&] { return clip.clips().isEmpty(); }));
        CHECK(becomesFree());
    }
    GnomeClip clip(shell);
    REQUIRE(user.hasHotkeys());
    const qint64 recorder = clip.recorders().value(0);
    killProcess(recorder, SIGSTOP); // else it starts Clip again
    killProcess(clip.clips().value(0));
    CHECK(becomesFree());
    killProcess(recorder, SIGCONT);
    REQUIRE(user.hasHotkeys(15'000));

    for (int i = 0; i < 10; ++i) {
        INFO(i);
        clip.end();
        clip.start();
        CHECK(user.hasHotkeys(3'000));
    }
}

TEST_CASE("Second start of Clip on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    const GnomeWindow program(shell, editor);
    GnomeClip clip(shell, {"alpha"});
    REQUIRE(user.hasHotkeys());
    clip.command();
    CHECK(user.sees(mainTitle));
    user.press({Alt, F4});
    REQUIRE(user.isGone(mainTitle));
    clip.command({"--quick"});
    CHECK(user.sees(quickTitle));
    user.press({Esc});
    REQUIRE(user.isGone(quickTitle));
    CHECK(QFileInfo::exists(windowSocket(shell)));
    shell.switchExtension(false);
    REQUIRE(eventually([&] { return !shell.ask("HasAction", {uint{V}}).value(0).toBool(); }));
    shell.switchExtension(true);
    REQUIRE(user.hasHotkeys(3'000));
    shell.activate(editor);
    user.quick();
    CHECK(user.sees(quickTitle));
    user.press({Esc});
    REQUIRE(user.sees(GnomeWindow::title));
    user.history();
    CHECK(user.sees(mainTitle));
}

TEST_CASE("Combination taken on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    const GnomeWindow program(shell, editor);
    REQUIRE(user.takes("<Control><Alt>v"));
    {
        const GnomeClip clip(shell);
        REQUIRE(user.hasHotkeys());
        user.quick();
        CHECK(eventually([&] { return shell.ask("TakenPresses").value(0).toInt() == 1; }));
        QTest::qWait(300);
        CHECK_FALSE(user.isThere(quickTitle));
        user.history();
        CHECK(user.sees(mainTitle));
    }
    // What the window says, here with this process as Clip.
    QDBusConnectionInterface* const names = shell.bus().interface();
    REQUIRE(eventually([&] { return names->registerService(clipName).value() == QDBusConnectionInterface::ServiceRegistered; }));
    {
        GnomeDesktop desktop(shell.bus());
        REQUIRE(desktop.listen());
        const auto hotkeys = makeGnomeHotkeys(desktop);
        const HistoryFile file;
        HistoryService service(file.path());
        SchemeSource scheme;
        MainWindow window(service, scheme, Wording(Language::Russian), [] { return QDateTime::currentDateTime(); }, MainWindow::Timings());
        window.attach(*hotkeys);
        window.openHistory();
        window.showFresh();
        const auto* message = window.findChild<QLabel*>("hotkeyTaken");
        REQUIRE(message);
        CHECK(eventually([&] { return message->isVisible(); }));
        CHECK(message->text() == u"Сочетание Ctrl+Alt+V («Быстрая вставка») уже занято другой программой. Назначьте в настройках системы своё "
                                 u"сочетание для команды clip --quick.");
        CHECK(hotkeys->state(Function::History).works == defaultHotkey(Function::History));
        desktop.stop();
        CHECK(hotkeys->state(Function::History) == HotkeyState());
        CHECK_FALSE(message->isVisible());
    }
    names->unregisterService(clipName);
}

TEST_CASE("Small window in front on GNOME")
{
    const GnomeShell shell({"CLIP_SHELL_MONITORS=2"});
    const User user(shell);
    GnomeWindow program(shell, editor);
    GnomeClip clip(shell, {"beta", "alpha"});
    REQUIRE(user.hasHotkeys());
    const QRect area = user.workArea(1);
    for (int i = 0; i < 25; ++i) {
        INFO(i);
        shell.ask("MoveTo", {editor, 1});
        shell.activate(editor);
        if (i % 5 == 4)
            clip.command({"--quick"});
        else
            user.quick();
        REQUIRE(user.sees(quickTitle));
        QRect frame;
        CHECK(eventually([&] {
            frame = user.frame(quickTitle);
            return area.contains(frame) && (frame.center() - area.center()).manhattanLength() <= 2;
        }, 1'000));
        INFO("window " << frame.x() << ' ' << frame.y() << ' ' << frame.width() << ' ' << frame.height());
        const bool isAlpha = i % 2 == 0;
        user.type(isAlpha ? QList<Code>{A, L, P} : QList<Code>{B, E, T});
        user.press({Enter});
        CHECK(eventually([&] { return user.clipboard() == (isAlpha ? "alpha" : "beta"); }));
        REQUIRE(user.isGone(quickTitle));
        QTest::qWait(200);
    }
    for (const QByteArray& key : program.keys())
        CHECK_FALSE(QByteArrayList{"a", "l", "p", "b", "e", "t"}.contains(key));
    CHECK_FALSE(saysReady(user));
}

TEST_CASE("Main window in front on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    const GnomeWindow program(shell, editor);
    GnomeClip clip(shell, {"alpha"});
    REQUIRE(user.hasHotkeys());
    for (const bool isHotkey : {true, false}) {
        const auto call = [&](int workspace) {
            isHotkey ? user.history() : clip.command();
            CHECK(user.sees(mainTitle));
            CHECK(user.workspace() == workspace);
        };
        INFO((isHotkey ? "hotkey" : "second start"));
        shell.activate(editor);
        call(0); // it was closed
        shell.activate(editor); // which covers it
        call(0);
        shell.ask("Minimise", {mainTitle});
        REQUIRE(user.sees(GnomeWindow::title));
        call(0);
        user.scene("next-workspace");
        REQUIRE(eventually([&] { return user.workspace() == 1 && user.activeTitle() != mainTitle; }));
        call(1);
        user.press({Alt, F4});
        REQUIRE(user.isGone(mainTitle));
        user.scene("first-workspace");
        REQUIRE(eventually([&] { return user.workspace() == 0; }));
    }
    // From the small window to the whole history.
    shell.activate(editor);
    user.quick();
    REQUIRE(user.sees(quickTitle));
    user.press({Tab});
    CHECK(user.sees(mainTitle));
    CHECK(user.isGone(quickTitle));
    CHECK_FALSE(saysReady(user));
}
