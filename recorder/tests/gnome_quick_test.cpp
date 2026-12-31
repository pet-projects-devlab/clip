#include "gnome_desktop.hpp"
#include "gnome_shell.hpp"
#include "hotkeys.hpp"
#include "main_window.hpp"
#include "recording_fixture.hpp"
#include "running_clip.hpp"
#include "settings.hpp"
#include "target_output.hpp"

#include <catch2/generators/catch_generators.hpp>

#include <QBuffer>
#include <QDir>
#include <QElapsedTimer>
#include <QDBusConnectionInterface>
#include <QImage>
#include <QFileInfo>
#include <QLabel>
#include <QLocalSocket>
#include <QTemporaryDir>

#include <algorithm>
#include <cstdio>
#include <utility>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

const QString clipName = QStringLiteral("org.clip.Clip");

QString windowSocket(const GnomeShell& shell) { return shell.runtime() + "/clip/window.sock"; }

const QString editor = QStringLiteral("org.example.Editor"); // has a desktop entry in gnome/tests/programs
const QString mainTitle = QStringLiteral("Clip"), quickTitle = QStringLiteral("Clip, quick paste — Clip");
const QString russianTitle = QStringLiteral("Clip, быстрая вставка — Clip");
const QString copiedPressCtrlV = QStringLiteral("Скопировано. Нажмите Ctrl+V");
const QString textUnsure = QStringLiteral("Если текст не появился, нажмите Ctrl+V");
const QString textElsewhere = QStringLiteral("Текст мог попасть в другое окно. Проверьте, прежде чем вставлять ещё раз");

enum Code : uint { Esc = 1, One, Two, Three, Four, Five, Tab = 15, E = 18, P = 25, Enter = 28, Ctrl = 29, A = 30, C = 46, H = 35, Shift = 42, L = 38, V = 47, B = 48, T = 20, Alt = 56, F4 = 62, F5 = 63, Down = 108, Win = 125, J = 36, Grave = 41, Comma = 51, Slash = 53,
                 Home = 102, PgUp = 104, End = 107, PgDown = 109, Insert = 110, Delete = 111, Pad0 = 82 };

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
    // Opens the small window of a Russian Clip and presses these keys there. The program below forgets the keys until then:
    // it has got Ctrl and Alt of the hotkey.
    void choose(TargetOutput& below, const QList<Code>& keys = {Enter}) const
    {
        quick();
        REQUIRE(sees(russianTitle));
        REQUIRE(below.becomesActive(false));
        below.forget();
        press(keys);
    }
    void choose(const QList<Code>& keys = {Enter}) const
    {
        quick();
        REQUIRE(sees(russianTitle));
        press(keys);
    }
    // The modifiers that GNOME takes for held down.
    uint held() const { return m_shell.ask("Held").value(0).toUInt(); }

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
    // What Clip tells the user.
    QStringList told() const { return m_shell.ask("Told").value(0).toStringList(); }
    [[nodiscard]] bool isTold(const QStringList& expected) const { return eventually([&] { return told() == expected; }); }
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

// For a Clip that finds this line among its settings.
QStringList settingsWith(const QByteArray& line)
{
    static const QTemporaryDir folder;
    REQUIRE(QDir(folder.path()).mkpath("clip"));
    QFile file(folder.filePath("clip/clip.conf"));
    REQUIRE(file.open(QIODevice::WriteOnly));
    REQUIRE(file.write("[program]\n" + line + "\n") > 0);
    return {"XDG_CONFIG_HOME=" + folder.path()};
}

// The real Clip in the session of this Shell, with some entries.
struct GnomeClip : RunningClip {
    explicit GnomeClip(const GnomeShell& shell, const QStringList& texts = {}, Program program = Real, const QStringList& more = {})
        : RunningClip(program, QStringList{"XDG_RUNTIME_DIR=" + shell.runtime(), // and the programs that the Shell knows
                                           "XDG_DATA_DIRS=" + qEnvironmentVariable("XDG_DATA_HOME") + ":/usr/local/share:/usr/share"}
                          + more)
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
    // What a label of its windows says; empty if it is not shown. Only of Quitting, like click().
    QString label(const QByteArray& name) { return QString::fromUtf8(answerTo('?' + name)); }
    [[nodiscard]] bool says(const QByteArray& name, const QString& text, int ms = 5'000)
    {
        QString said;
        if (eventually([&] { return (said = label(name)) == text; }, ms))
            return true;
        UNSCOPED_INFO(name.toStdString() << " says: " << said.toStdString());
        return false;
    }
    void click(const QByteArray& button) { answerTo('!' + button); }

private:
    QByteArray answerTo(const QByteArray& question)
    {
        process.readAllStandardOutput();
        process.write(question + '\n');
        QByteArray answer;
        REQUIRE(eventually([&] { return (answer += process.readAllStandardOutput()).endsWith('\n'); }));
        return answer.chopped(1);
    }
};

const QStringList inRussian{"LANG=ru_RU.UTF-8"};

// clip-target in the session of a Shell.
class GnomeTarget : public TargetOutput {
public:
    enum Kind { Wayland, X11 };

    explicit GnomeTarget(const GnomeShell& shell, const QStringList& options = {}, Kind kind = Wayland) : m_shell(shell)
    {
        for (const char* option : {"--desktop-file", "--class"}) {
            if (options.contains(option))
                m_class = options[options.indexOf(option) + 1];
        }
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert("QT_QPA_PLATFORM", kind == X11 ? "xcb" : "wayland");
        m_process.setProcessEnvironment(environment);
        m_process.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        m_process.start(QStringLiteral(CLIP_TARGET), options);
        if (options.contains("--windows"))
            return; // the test does the rest
        activate();
    }
    ~GnomeTarget()
    {
        m_process.kill();
        m_process.waitForFinished();
    }
    void activate()
    {
        m_shell.activate(m_class);
        REQUIRE(becomesActive());
    }
    void write(const QByteArray& input) { m_process.write(input); }
    QString name() const { return m_class; }

private:
    QByteArray newOutput() override
    {
        QCoreApplication::processEvents();
        return m_process.readAllStandardOutput();
    }

    const GnomeShell& m_shell;
    QString m_class = QStringLiteral("org.example.target");
    QProcess m_process;
};

// What has happened since the last call: which window had the hotkey, and which one each key of the paste.
struct Timeline {
    explicit Timeline(const GnomeShell& shell) : lines(shell.ask("Timeline").value(0).toStringList())
    {
        for (const QString& line : std::as_const(lines)) {
            const QString what = line.section(' ', 1, 1), window = line.section(" in ", 1);
            if (what == u"hotkey")
                hotkeyIn = window;
            else if (what == u"down" || what == u"up")
                (what == u"down" ? downIn : upIn) << window;
        }
    }
    QStringList lines;
    QString hotkeyIn;
    QStringList downIn, upIn;
};

const QByteArrayList ctrlV{"down 37", "down 55", "up 55", "up 37"};

QByteArray smallPicture()
{
    QByteArray picture;
    QBuffer buffer(&picture);
    QImage image(20, 10, QImage::Format_RGB32);
    image.fill(Qt::red);
    REQUIRE(image.save(&buffer, "PNG"));
    return picture;
}
// For the options of clip-offer.
QString escaped(const QByteArray& bytes)
{
    QString result;
    for (const char byte : bytes)
        result += "\\x" + QString::fromLatin1(QByteArray(1, byte).toHex());
    return result;
}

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
    for (int i = 0; i < 20; ++i) {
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

TEST_CASE("Update of Clip on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    GnomeClip clip(shell, {"alpha"}, RunningClip::Real, {"CLIP_TEST_TIMES=files-look=100,files-settle=600,take-over=100,check=10000,quiet=100"});
    REQUIRE(user.hasHotkeys());
    GnomeTarget target(shell, {"--takes", "text"});
    target.activate();
    user.quick();
    REQUIRE(user.sees(quickTitle));
    const QList<qint64> running = clip.clips();
    // As a package manager does it: the new file is renamed over the old one.
    for (const auto& [source, program] : {std::pair(QString(CLIP_NEXT), clip.clipProgram()), std::pair(QString(CLIP_NEXT_RECORDER), clip.recorderProgram())}) {
        REQUIRE(QFile::copy(source, program + ".new"));
        REQUIRE(std::rename(QFile::encodeName(program + ".new").constData(), QFile::encodeName(program).constData()) == 0);
    }
    QTest::qWait(2'000);
    CHECK(clip.clips().isEmpty()); // the old one, whose file has no name any more, waits for the end of the paste
    CHECK(user.isThere(quickTitle));
    user.press({Enter});
    CHECK(target.gets("alpha"));
    QTest::qWait(1'000);
    CHECK(clip.clips().isEmpty()); // and for the end of its own copy
    {
        const Offering offer({"--text", "beta"});
        CHECK(eventually([&] { return clip.isRecording(); }, 15'000));
    }
    CHECK(clip.clips() == running); // it has replaced itself; after a crash the recorder would have started another
    REQUIRE(user.hasHotkeys());
    CHECK(clip.titles() == QStringList{"beta", "alpha"});
    target.activate();
    user.quick();
    REQUIRE(user.sees(quickTitle));
    user.press({Enter});
    CHECK(target.gets("beta"));
    CHECK_FALSE(clip.errors().contains("clip: "));
}

// So it is after an update, too, when a hotkey was pressed while the new version took over.
TEST_CASE("First start of Clip with its small window on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    GnomeClip clip(shell, {"alpha"}, RunningClip::Real, {"CLIP_TEST_TIMES=log=1"});
    REQUIRE(user.hasHotkeys());
    GnomeTarget target(shell, {"--takes", "text"});
    target.activate();
    clip.end();
    clip.start({"--quick"});
    REQUIRE(user.sees(quickTitle));
    CHECK(target.becomesActive(false));
    user.press({Enter});
    const bool hasArrived = target.gets("alpha");
    INFO(user.told().join(" | ").toStdString() << "\n" << clip.errors().toStdString());
    CHECK(hasArrived);
}

TEST_CASE("User goes on while the first window waits for the extension")
{
    const GnomeShell shell;
    const User user(shell);
    GnomeClip clip(shell, {"alpha"}, RunningClip::Real, {"CLIP_TEST_TIMES=first-window=10000"});
    REQUIRE(user.hasHotkeys());
    shell.switchExtension(false);
    clip.end();
    QElapsedTimer waiting;
    waiting.start();
    SECTION("the main window is opened by hand and closed")
    {
        clip.start({"--quick"});
        clip.command();
        REQUIRE(user.sees(mainTitle));
        user.press({Alt, F4});
        REQUIRE(user.isGone(mainTitle));
    }
    SECTION("the small window is called again, as if it was open")
    {
        clip.start({"--quick"});
        clip.command({"--quick"});
    }
    REQUIRE_FALSE(waiting.hasExpired(9'000)); // else it proves nothing
    QTest::qWait(static_cast<int>(12'000 - waiting.elapsed()));
    CHECK_FALSE(user.isThere(quickTitle));
    CHECK_FALSE(user.isThere(mainTitle));
    clip.command({"--quick"});
    CHECK(eventually([&] { return user.isThere(quickTitle); }));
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
        const QTemporaryDir folder;
        Settings settings(folder.filePath("clip.conf"));
        const auto hotkeys = makeGnomeHotkeys(desktop, settings);
        const HistoryFile file;
        HistoryService service(file.path());
        AppearanceSource scheme;
        MainWindow window(service, scheme, Wording(Language::Russian), [] { return QDateTime::currentDateTime(); }, MainWindow::Timings());
        window.attach(*hotkeys);
        window.openHistory();
        window.showFresh();
        const auto* message = window.findChild<QLabel*>("hotkeyTaken");
        REQUIRE(message);
        CHECK(eventually([&] { return message->isVisible(); }));
        CHECK(message->text() == u"Сочетание Ctrl+Alt+V («Быстрая вставка») занято другой программой.");
        CHECK(hotkeys->state(Function::History).works == defaultHotkey(Function::History));
        desktop.stop();
        CHECK(hotkeys->state(Function::History) == HotkeyState{.wanted = defaultHotkey(Function::History)});
        CHECK_FALSE(message->isVisible());
    }
    names->unregisterService(clipName);
}

namespace {

// Clip's part that holds the hotkeys, in this process, with settings in a file.
class ChangedInShell {
public:
    explicit ChangedInShell(const GnomeShell& shell, const QByteArray& written = {}) : user(shell), desktop(shell.bus()), m_names(shell.bus().interface())
    {
        if (!written.isEmpty()) {
            QFile file(path());
            REQUIRE(file.open(QIODevice::WriteOnly));
            REQUIRE(file.write(written) == written.size());
        }
        settings.emplace(path());
        REQUIRE(eventually([&] { return m_names->registerService(clipName).value() == QDBusConnectionInterface::ServiceRegistered; }));
        REQUIRE(desktop.listen());
        hotkeys = makeGnomeHotkeys(desktop, *settings);
        QObject::connect(hotkeys.get(), &Hotkeys::pressed, hotkeys.get(), [this](Function function) { m_pressed << function; });
        REQUIRE(eventually([&] { return hotkeys->canBeSet(); }, 10'000));
    }
    ~ChangedInShell()
    {
        hotkeys.reset();
        desktop.stop();
        m_names->unregisterService(clipName);
    }
    QString path() const { return m_folder.filePath("clip.conf"); }
    Refusals changeTo(const Combinations& wanted)
    {
        std::optional<Refusals> result;
        hotkeys->change(wanted, [&](const Refusals& refusals) { result = refusals; });
        REQUIRE(eventually([&] { return result.has_value(); }, 10'000));
        return *result;
    }
    QList<Function> presses(const QList<Code>& codes)
    {
        m_pressed.clear();
        user.press(codes);
        QTest::qWait(300);
        return std::exchange(m_pressed, {});
    }

    const User user;
    GnomeDesktop desktop;
    std::optional<Settings> settings;
    std::unique_ptr<Hotkeys> hotkeys;

private:
    QDBusConnectionInterface* const m_names;
    const QTemporaryDir m_folder;
    QList<Function> m_pressed;
};

const QKeySequence winB("Meta+B");

} // namespace

TEST_CASE("Combination changed on GNOME")
{
    const GnomeShell shell;
    const GnomeWindow program(shell, editor);
    ChangedInShell clip(shell);
    CHECK(clip.hotkeys->functions() == QList{Function::Quick, Function::History, Function::Pause});
    CHECK(clip.changeTo({{Function::Quick, winB}, {Function::Pause, QKeySequence("Meta+Ctrl+J")}}).isEmpty());
    const auto works = [&] {
        CHECK(clip.presses({Win, B}) == QList{Function::Quick});
        CHECK(clip.presses({Ctrl, Alt, V}).isEmpty());
        CHECK(clip.presses({Ctrl, Alt, H}) == QList{Function::History});
        CHECK(clip.presses({Win, Ctrl, J}) == QList{Function::Pause});
        CHECK(clip.hotkeys->state(Function::Quick) == HotkeyState{.works = winB, .wanted = winB});
    };
    works();
    // One of GNOME itself, and one of Clip.
    CHECK(clip.changeTo({{Function::Quick, QKeySequence("Meta+V")}}) == Refusals{{Function::Quick, {.isTaken = true}}});
    CHECK(clip.changeTo({{Function::Quick, defaultHotkey(Function::History)}}) == Refusals{{Function::Quick, {.isTaken = true, .holder = Function::History}}});
    works();
    const auto restart = [&] { // of the extension
        shell.switchExtension(false);
        REQUIRE(eventually([&] { return !clip.hotkeys->canBeSet(); }));
        CHECK(clip.hotkeys->state(Function::Quick) == HotkeyState{.wanted = winB});
        CHECK(clip.changeTo({{Function::Quick, QKeySequence("Meta+Ctrl+B")}}) == Refusals{{Function::Quick, Refused()}});
        shell.switchExtension(true);
    };
    restart();
    REQUIRE(eventually([&] { return clip.hotkeys->canBeSet(); }));
    works();

    // While one is entered they rest, also those that have just been chosen, and also for an extension that comes back.
    clip.hotkeys->rest(true);
    const auto rests = [&] {
        QTest::qWait(300);
        CHECK(clip.presses({Win, B}).isEmpty());
        CHECK_FALSE(shell.ask("HasAction", {uint{H}}).value(0).toBool());
    };
    rests();
    CHECK(clip.changeTo({{Function::Quick, QKeySequence("Meta+Ctrl+B")}}).isEmpty());
    CHECK(clip.presses({Win, Ctrl, B}).isEmpty());
    CHECK(clip.changeTo({{Function::Quick, winB}}).isEmpty());
    rests();
    restart();
    rests();
    clip.hotkeys->rest(false);
    REQUIRE(eventually([&] { return clip.hotkeys->canBeSet(); }));
    works();
    // It ends before the desktop has answered.
    clip.hotkeys->rest(true);
    std::optional<Refusals> result;
    clip.hotkeys->change({{Function::Quick, QKeySequence("Meta+Ctrl+B")}}, [&](const Refusals& refusals) { result = refusals; });
    clip.hotkeys->rest(false);
    REQUIRE(eventually([&] { return result.has_value(); }));
    CHECK(result->isEmpty());
    CHECK(clip.presses({Win, Ctrl, B}) == QList{Function::Quick});
}

TEST_CASE("Navigation keys as hotkeys on GNOME")
{
    const GnomeShell shell;
    const GnomeWindow program(shell, editor);
    ChangedInShell clip(shell);
    const Function functions[]{Function::Quick, Function::History, Function::Pause};
    std::size_t turn = 0;
    QStringList taken;
    for (const auto& [held, codes] : {std::pair(QString("Meta+"), QList<Code>{Win}), {"Meta+Shift+", {Win, Shift}}, {"Meta+Ctrl+", {Win, Ctrl}}, {"Meta+Alt+", {Win, Alt}}}) {
        for (const auto& [name, code] : {std::pair("Ins", Insert), {"Del", Delete}, {"Home", Home}, {"End", End}, {"PgUp", PgUp}, {"PgDown", PgDown}}) {
            INFO(held.toStdString() << name);
            const Function function = functions[turn++ % 3];
            const QKeySequence keys(held + name);
            if (const Refusals refusals = clip.changeTo({{function, keys}}); !refusals.isEmpty()) {
                CHECK(refusals == Refusals{{function, {.isTaken = true}}});
                CHECK(clip.hotkeys->state(function).works != keys);
                taken << held + name;
                continue;
            }
            CHECK(clip.hotkeys->state(function) == HotkeyState{.works = keys, .wanted = keys});
            CHECK(clip.presses(codes + QList<Code>{code}) == QList{function});
        }
    }
    INFO("taken: " << taken.join(' ').toStdString());
    CHECK(taken == QStringList{"Meta+Home", "Meta+End", "Meta+PgUp", "Meta+PgDown", "Meta+Shift+Home", "Meta+Shift+End", "Meta+Shift+PgUp", "Meta+Shift+PgDown"});
}

TEST_CASE("Navigation key that is taken on GNOME")
{
    const GnomeShell shell;
    {
        const GnomeWindow program(shell, editor);
        ChangedInShell clip(shell, "[hotkeys]\nquickKeys=Meta+PgUp\npauseKeys=Meta+Ins\n");
        CHECK(clip.hotkeys->state(Function::Quick) == HotkeyState{.isTaken = true, .wanted = QKeySequence("Meta+PgUp")});
        CHECK(takenText(*clip.hotkeys, Wording(Language::Russian)) == u"Сочетание Win+PgUp («Быстрая вставка») занято другой программой.");
        CHECK(clip.presses({Win, PgUp}).isEmpty());
        CHECK(clip.presses({Win, Insert}) == QList{Function::Pause}); // kept, too
    }
    // Entered on the page it never comes to Clip.
    const User user(shell);
    GnomeClip clip(shell, {}, RunningClip::Quitting, inRussian);
    REQUIRE(user.hasHotkeys());
    clip.command({"--settings"});
    REQUIRE(user.sees("Clip — настройки — Clip"));
    clip.click("hotkeysItem");
    REQUIRE(clip.says("historyKeys", "Ctrl+Alt+H"));
    clip.click("quickKeys");
    user.press({Win, PgUp});
    QTest::qWait(500);
    CHECK(clip.label("quickReason").isEmpty());
    CHECK_FALSE(clip.label("quickKeys").contains("PgUp"));
    REQUIRE(user.sees("Clip — настройки — Clip"));
    clip.click("quickKeys");
    user.press({Win, Pad0});
    CHECK(clip.says("quickReason", "Клавиши цифрового блока не подойдут."));
    user.press({Win, Insert});
    CHECK(clip.says("quickKeys", "Win+Ins"));
    CHECK(clip.label("quickReason").isEmpty());
    QTest::qWait(300);
    user.press({Win, Insert});
    CHECK(user.sees(russianTitle));
}

TEST_CASE("Default is taken on GNOME")
{
    const GnomeShell shell;
    const GnomeWindow program(shell, editor);
    ChangedInShell clip(shell);
    REQUIRE(clip.changeTo({{Function::Quick, winB}}).isEmpty());
    REQUIRE(clip.user.takes("<Control><Alt>v"));
    CHECK(clip.changeTo({{Function::Quick, defaultHotkey(Function::Quick)}}) == Refusals{{Function::Quick, {.isTaken = true}}});
    CHECK(clip.hotkeys->state(Function::Quick) == HotkeyState{.works = winB, .wanted = winB});
    CHECK(clip.presses({Win, B}) == QList{Function::Quick});
    CHECK(clip.presses({Ctrl, Alt, V}).isEmpty());
    CHECK(shell.ask("TakenPresses").value(0).toInt() == 1);
}

TEST_CASE("One choice for GNOME and X11")
{
    const GnomeShell shell;
    {
        const GnomeWindow program(shell, editor);
        ChangedInShell clip(shell);
        CHECK(clip.changeTo({{Function::Quick, winB}, {Function::History, {}}}).isEmpty());
        CHECK(bytesOf(clip.path()) == "[hotkeys]\nhistoryKeys=\nquickKeys=Meta+B\n");
        // Then in a session of X11 with the same file; here it is the display that the Shell has for programs of X11.
        Settings settings(clip.path());
        const auto onX11 = makeX11Hotkeys(settings);
        CHECK(eventually([&] { return onX11->state(Function::Quick) == HotkeyState{.works = winB, .wanted = winB}; }));
        CHECK(onX11->state(Function::History) == HotkeyState());
    }
    // The same combination twice in it: only the first one of the page has it.
    const GnomeWindow program(shell, editor);
    ChangedInShell clip(shell, "[hotkeys]\nquickKeys=Meta+B\npauseKeys=Meta+B\nplainKeys=Meta+B\n");
    CHECK(clip.hotkeys->state(Function::Pause) == HotkeyState{.isTaken = true, .wanted = winB, .holder = Function::Quick});
    CHECK(clip.presses({Win, B}) == QList{Function::Quick});
}

TEST_CASE("Combination entered on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    GnomeClip clip(shell, {}, RunningClip::Quitting, inRussian);
    REQUIRE(user.hasHotkeys());
    const auto openPage = [&] {
        clip.command({"--settings"});
        REQUIRE(user.sees("Clip — настройки — Clip"));
        clip.click("hotkeysItem");
        REQUIRE(clip.says("historyKeys", "Ctrl+Alt+H"));
    };
    const auto opensQuick = [&](const QList<Code>& codes) {
        user.press(codes);
        const bool isOpen = user.sees(russianTitle, 1'000);
        if (isOpen)
            user.press({Esc});
        CHECK(user.isGone(russianTitle));
        return isOpen;
    };
    openPage();
    CHECK(clip.label("quickKeys") == u"Ctrl+Alt+V");
    CHECK(clip.label("pauseKeys") == u"Не задано");
    CHECK(clip.label("plainKeys").isEmpty());
    CHECK(clip.label("plainOnGnome") == u"Вставить без оформления можно в окне Clip: Shift+Enter.");

    clip.click("quickKeys");
    user.key(Win, true); // GNOME does not tell of it before another key goes down
    user.key(B, true);
    CHECK(clip.says("quickKeys", "Win+B"));
    QTest::qWait(1'000); // both are still held
    CHECK_FALSE(user.isThere(russianTitle));
    user.key(B, false);
    user.key(Win, false);
    REQUIRE_FALSE(user.hasHotkeys(500)); // Ctrl+Alt+V is nobody's now
    CHECK(opensQuick({Win, B}));
    // One of GNOME, here the list of its messages, never reaches the field.
    clip.click("quickKeys");
    user.press({Win, V});
    CHECK(clip.says("quickKeys", "Win+B"));
    CHECK(clip.label("quickReason").isEmpty());
    user.press({Win, V});
    REQUIRE(user.sees("Clip — настройки — Clip"));
    CHECK(opensQuick({Win, B}));
    // One of Clip itself is named, and does not act.
    clip.click("quickKeys");
    user.history();
    CHECK(clip.says("quickReason", "Ctrl+Alt+H уже занято: в Clip это «Открыть всю историю»."));
    CHECK_FALSE(user.isThere(mainTitle));
    user.press({Esc});

    // With the Russian layout. GNOME itself has some of them without Ctrl.
    user.setLayout("ru");
    for (const auto& [code, sign] : {std::pair(Comma, ","), {Grave, "`"}, {Slash, "/"}, {V, "V"}}) {
        INFO(sign);
        clip.click("quickKeys");
        user.press({Win, Ctrl, code});
        CHECK(clip.says("quickKeys", QString("Win+Ctrl+") + sign));
        QTest::qWait(300);
        CHECK(opensQuick({Win, Ctrl, code}));
    }
    user.setLayout("us");
    CHECK(opensQuick({Win, Ctrl, V}));

    for (const bool isEntering : {false, true}) { // when it is killed
        INFO(isEntering);
        if (isEntering) {
            openPage();
            clip.click("quickKeys");
            CHECK(clip.says("quickKeys", "Нажмите сочетание…"));
        }
        clip.end();
        clip.start();
        REQUIRE(eventually([&] { return shell.ask("HasAction", {uint{H}}).value(0).toBool(); }));
        CHECK(opensQuick({Win, Ctrl, V}));
        CHECK_FALSE(opensQuick({Ctrl, Alt, V}));
    }
}

TEST_CASE("Pause by a hotkey on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    GnomeClip clip(shell, {"alpha"}, RunningClip::Real, inRussian + settingsWith("[hotkeys]\npauseKeys=Meta+Ctrl+J"));
    REQUIRE(user.hasHotkeys());
    const GnomeWindow program(shell, editor);
    user.press({Win, Ctrl, J});
    CHECK(user.isTold({"Запись приостановлена"}));
    CHECK_FALSE(clip.records("while paused"));
    user.press({Win, Ctrl, J});
    CHECK(eventually([&] { return user.told().contains("Запись возобновлена"); }));
    CHECK(clip.records("after it"));
    CHECK(clip.has({"after it", "alpha"}));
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

TEST_CASE("Paste on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    GnomeClip clip(shell, {"plain words"}, RunningClip::Real, inRussian);
    const QByteArray html = "<b>bold words</b>", files = "file:///tmp/one\r\nfile:///tmp/two\r\n";
    const QByteArray picture = smallPicture();
    int entries = 1;
    for (const QStringList& copy : {QStringList{"--text", "bold words", "--html", html}, QStringList{"--format", "image/png=" + escaped(picture)},
                                    QStringList{"--files", "file:///tmp/one", "file:///tmp/two"}}) {
        const Offering offer(copy);
        REQUIRE(eventually([&, wanted = ++entries] { return clip.titles().size() == wanted; }));
    }
    REQUIRE(user.hasHotkeys());
    GnomeTarget target(shell);
    for (const char* layout : {"us", "ru"}) {
        user.setLayout(layout);
        // The files are the newest entry and stay so: a choice moves nothing.
        for (const auto& [digit, content] : {std::pair(Four, QByteArray("plain words")), std::pair(Three, html), std::pair(Two, picture), std::pair(One, files)}) {
            INFO(layout << ", " << content.size() << " bytes");
            user.choose(target, {Alt, digit});
            CHECK(target.gets(content));
            CHECK(target.becomesActive());
            CHECK(eventually([&] { return target.keys().contains("up 37"); }));
            CHECK(target.keys().count("down 55") == 1);
            QTest::qWait(1'200); // longer than the wait for the proof
            // Without a portal Clip gives the list also in the portal's format, which Qt 6.12 adds to files.
            const auto isPortals = [](const QByteArray& line) { return line.startsWith("pasted application/vnd.portal.filetransfer "); };
            const auto lines = target.lines();
            CHECK(target.count(content) - (content == files ? std::ranges::count_if(lines, isPortals) : 0) == 1);
            CHECK(user.told() == QStringList());
        }
    }
    {
        GnomeTarget manager(shell, {"--desktop-file", "org.example.files", "--takes", "files"}); // asks for nothing else
        user.choose(manager, {Alt, One});
        CHECK(manager.gets(files));
        QTest::qWait(1'200);
        CHECK(user.told() == QStringList());
    }
    GnomeTarget old(shell, {"--class", "Example", "--takes", "text"}, GnomeTarget::X11); // of the two names of a text there only one
    for (const char* layout : {"ru", "us"}) {
        INFO(layout << ", X11");
        user.setLayout(layout);
        user.choose(old, {Alt, Four});
        CHECK(old.gets("plain words"));
        CHECK(old.becomesActive());
        CHECK(eventually([&] { return old.keys().contains("up 37"); }));
        QTest::qWait(1'200);
        CHECK(old.keys().count("down 55") == 1);
        CHECK(old.count("plain words") == 1);
    }
    CHECK(clip.titles().size() == 4);
    CHECK_FALSE(clip.errors().contains("Secret title"));
}

namespace {

// The second window takes the keyboard when it opens, however late, or GNOME 50 and later leave it where it is.
void openBoth(const GnomeShell& shell, const User& user)
{
    const QString second = QStringLiteral("Secret title 2");
    REQUIRE(eventually([&] { return user.isThere("Secret title 1") && user.isThere(second); }, 20'000));
    REQUIRE(eventually([&] { return shell.ask("Activate", {second}).value(0).toBool() && user.activeTitle() == second; }));
    QTest::qWait(300);
}

} // namespace

TEST_CASE("Program below is the target on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    const GnomeClip clip(shell, {"alpha"}, RunningClip::Real, inRussian);
    REQUIRE(user.hasHotkeys());
    GnomeTarget two(shell, {"--windows", "2"});
    openBoth(shell, user);
    for (const QByteArray number : {"1", "2", "1"}) {
        INFO(number.toStdString());
        const QString title = "Secret title " + number;
        REQUIRE(eventually([&] { return shell.ask("Activate", {title}).value(0).toBool() && user.activeTitle() == title; }));
        QTest::qWait(200);
        const qsizetype before = two.lines().size();
        shell.ask("Timeline");
        user.choose();
        CHECK(eventually([&] { return two.lines().sliced(before).join('\n').count(number + ":pasted text/plain ") == 1; }));
        QTest::qWait(300);
        const QByteArray all = two.lines().sliced(before).join('\n');
        CHECK_FALSE(all.contains((number == "1" ? "2" : "1") + QByteArray(":pasted")));
        CHECK(user.activeTitle() == title);
        const Timeline timeline(shell);
        INFO(timeline.lines.join('\n').toStdString());
        CHECK(timeline.hotkeyIn.contains(title));
        CHECK(timeline.downIn == QStringList(2, timeline.hotkeyIn));
        CHECK(timeline.upIn == QStringList(2, timeline.hotkeyIn));
    }
}

TEST_CASE("No target on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    GnomeClip clip(shell, {"alpha"}, RunningClip::Real, inRussian);
    REQUIRE(user.hasHotkeys());
    GnomeTarget first(shell);
    QStringList told;
    const auto onlyCopies = [&](bool isCommand) {
        shell.ask("SetPicture", {QByteArray("something else")}); // the newest entry from now on
        REQUIRE(eventually([&] { return clip.titles().size() == 2; }));
        if (isCommand) {
            clip.command({"--quick"});
            REQUIRE(user.sees(russianTitle));
            user.press({Alt, Two});
        } else {
            user.choose({Alt, Two});
        }
        told << copiedPressCtrlV;
        CHECK(user.isTold(told));
        CHECK(eventually([&] { return user.clipboard() == "alpha"; }));
    };
    user.scene("next-workspace");
    REQUIRE(user.sees({}));
    first.forget();
    onlyCopies(false);
    REQUIRE(user.sees({}));
    onlyCopies(true);
    CHECK(first.keys().isEmpty());
    CHECK(user.workspace() == 1);
    user.scene("first-workspace");
    {
        GnomeTarget dialog(shell, {"--desktop-file", "gcr4-ssh-askpass"});
        first.forget();
        onlyCopies(false);
        CHECK_FALSE(dialog.keys().contains("down 55"));
        CHECK(dialog.pasted().isEmpty());
    }
    GnomeTarget closing(shell, {"--desktop-file", "org.example.other"});
    first.forget();
    user.quick();
    REQUIRE(user.sees(russianTitle));
    closing.write("close\n");
    REQUIRE(eventually([&] { return closing.lines().contains("closed"); }));
    REQUIRE(user.isGone(closing.name()));
    user.press({Enter});
    told << copiedPressCtrlV;
    CHECK(user.isTold(told));
    QTest::qWait(300);
    CHECK(first.pasted().isEmpty());
    CHECK_FALSE(first.keys().contains("down 55"));
}

TEST_CASE("Terminals get the keys that work")
{
    const GnomeShell shell;
    const User user(shell);
    const GnomeClip clip(shell, {"alpha"}, RunningClip::Real, inRussian);
    REQUIRE(user.hasHotkeys());
    const QByteArrayList insert{"down 37", "down 62", "down 118", "up 118", "up 62", "up 37"}, shiftV{"down 37", "down 62", "down 55", "up 55", "up 62", "up 37"};
    QStringList told;
    for (const auto& [id, option, keys, name] : {std::tuple("org.gnome.Ptyxis", "--insert", insert, "Ctrl+Shift+Insert"),
                                                 std::tuple("org.gnome.Console", "--insert", insert, "Ctrl+Shift+Insert"),
                                                 std::tuple("org.gnome.Terminal", "--terminal", shiftV, "Ctrl+Shift+V")}) {
        INFO(id);
        {
            GnomeTarget target(shell, {"--desktop-file", id, option});
            user.choose(target);
            CHECK(target.gets("alpha"));
            CHECK(eventually([&, wanted = keys] { return target.keys() == wanted; }));
            QTest::qWait(1'200);
            CHECK(user.told() == told);
        }
        GnomeTarget target(shell, {"--desktop-file", id, "--takes", "nothing"});
        user.choose();
        told << QStringLiteral("Скопировано. Нажмите ") + name;
        CHECK(user.isTold(told));
    }
}

TEST_CASE("Another window takes the keyboard on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    // On a busy computer Clip takes longer to look at the target's files; the checks come after that.
    const bool isSlow = GENERATE(false, true);
    INFO("slow: " << isSlow);
    const GnomeClip clip(shell, {"alpha"}, RunningClip::Real, inRussian + (isSlow ? QStringList{"CLIP_TEST_TIMES=target-pipes-before=250"} : QStringList()));
    REQUIRE(user.hasHotkeys());
    GnomeTarget other(shell, {"--desktop-file", "org.example.other"});
    GnomeTarget target(shell);
    QStringList told;
    // The first check comes within 20 ms after the keyboard, the second one 30 ms after the first.
    for (const int ms : isSlow ? QList<int>{0, 100, 200} : QList<int>{0, 25}) {
        INFO(ms);
        target.activate();
        target.forget();
        other.forget();
        user.quick();
        REQUIRE(user.sees(russianTitle));
        shell.ask("OnFocus", {target.name(), "activate", other.name(), ms});
        user.press({Enter});
        told << copiedPressCtrlV;
        CHECK(user.isTold(told));
        CHECK(other.becomesActive()); // its own word can come after that of Clip
        for (GnomeTarget* one : {&target, &other}) {
            CHECK(one->pasted().isEmpty());
            CHECK_FALSE(one->keys().contains("down 55"));
        }
    }
}

namespace {

// Another window of the target's program gets the keyboard at every step of a paste, from the first check over the pause and
// each key until long after its end. `key` is the last one of the combination.
void moveAtEveryStep(const QStringList& options, GnomeTarget::Kind kind, const QByteArray& key)
{
    const GnomeShell shell;
    const User user(shell);
    GnomeClip clip(shell, {"alpha"}, RunningClip::Real, inRussian + QStringList{"CLIP_TEST_TIMES=log=1"});
    REQUIRE(user.hasHotkeys());
    GnomeTarget two(shell, QStringList{"--windows", "2"} + options, kind);
    openBoth(shell, user);
    const QString first = "Secret title 1", second = "Secret title 2";
    qsizetype told = 0;
    int tried = 0, arrived = 0, withheld = 0, elsewhere = 0, needless = 0;
    for (int ms = 0; ms <= 250; ms += ms < 130 ? 10 : 30) {
        INFO(ms);
        REQUIRE(eventually([&] { return shell.ask("Activate", {first}).value(0).toBool() && user.activeTitle() == first; }));
        QTest::qWait(100);
        user.quick();
        REQUIRE(user.sees(russianTitle));
        const qsizetype before = two.lines().size(), logged = clip.errors().size();
        shell.ask("Timeline");
        shell.ask("OnFocus", {first, "activate", second, ms});
        user.press({Enter});
        CHECK(user.sees(second));
        const auto said = [&] { return two.lines().sliced(before).join('\n'); };
        CHECK(eventually([&] { return said().contains("1:pasted") || user.told().size() > told; }));
        QTest::qWait(300);
        const Timeline timeline(shell);
        INFO(timeline.lines.join('\n').toStdString() << "\n" << said().toStdString());
        CHECK(timeline.downIn == QStringList(timeline.downIn.size(), timeline.downIn.value(0)));
        CHECK((timeline.downIn.isEmpty() || timeline.downIn.first().contains(first)));
        CHECK(timeline.downIn.size() == timeline.upIn.size());
        CHECK(user.held() == 0);
        const bool isTold = user.told().size() > told, isThere = said().contains("1:pasted");
        const QStringList words = user.told().sliced(told);
        INFO("told: " << words.join('/').toStdString() << "\n" << clip.errors().sliced(logged).toStdString());
        // The X server can still give an X11 program's V to another window. Then it has to be said, each time.
        const bool isInSecond = said().contains("2:down " + key) || said().contains("2:pasted");
        if (isInSecond && kind == GnomeTarget::X11)
            CHECK(words == QStringList{textElsewhere});
        else
            CHECK_FALSE(isInSecond);
        // Pressing the keys once more would be a second paste.
        if (isInSecond || said().contains("1:down " + key))
            CHECK_FALSE(words.join('/').contains("Скопировано. Нажмите"));
        elsewhere += isInSecond;
        needless += isThere && isTold;
        CHECK((isTold || isThere)); // never lost without a word
        // On a busy computer the look into the target's files can take longer than Clip waits for it. With X11 nobody can be certain.
        if (kind == GnomeTarget::Wayland && isTold && isThere)
            CHECK((words.size() == 1 && words.first().startsWith(QStringLiteral("Если текст не появился, нажмите "))));
        told = user.told().size();
        ++tried;
        arrived += isThere;
        withheld += !isThere;
    }
    std::printf("clip-test: %d pastes tried, %d arrived, %d with a message all the same, %d in the other window and told, %d only copied%s\n", tried, arrived, needless,
                elsewhere, withheld - elsewhere, arrived == 0 ? ", NONE GOT THROUGH" : "");
    std::fflush(stdout);
    CHECK(withheld > 0); // both have happened
    CHECK(arrived > 0);
}

} // namespace

TEST_CASE("Another window of the program takes the keyboard at every step")
{
    moveAtEveryStep({}, GnomeTarget::Wayland, "55");
}

TEST_CASE("Another window of an X11 program takes the keyboard at every step")
{
    moveAtEveryStep({"--class", "Example", "--takes", "text"}, GnomeTarget::X11, "55");
}

TEST_CASE("Another window of a terminal takes the keyboard at every step")
{
    SECTION("Ctrl+Shift+V") { moveAtEveryStep({"--desktop-file", "org.gnome.Terminal", "--terminal"}, GnomeTarget::Wayland, "55"); }
    SECTION("Ctrl+Shift+Insert") { moveAtEveryStep({"--desktop-file", "org.gnome.Ptyxis", "--insert"}, GnomeTarget::Wayland, "118"); }
}

TEST_CASE("Nobody knows which window got the keys")
{
    const GnomeShell shell;
    const User user(shell);
    const GnomeClip clip(shell, {"alpha"}, RunningClip::Real, inRussian);
    REQUIRE(user.hasHotkeys());
    GnomeTarget target(shell, {"--takes", "text"});
    shell.ask("Unasked", {true});
    user.choose(target);
    CHECK(user.isTold({textElsewhere}));
    QTest::qWait(1'200);
    CHECK(target.pasted().size() == 1); // not a second time
    CHECK(target.keys() == ctrlV);
    CHECK(user.held() == 0);
}

TEST_CASE("Modifier held on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    const GnomeClip clip(shell, {"alpha"}, RunningClip::Real, inRussian);
    REQUIRE(user.hasHotkeys());
    GnomeTarget target(shell);
    const auto holdAlt = [&](int ms) {
        target.forget();
        user.quick();
        REQUIRE(user.sees(russianTitle));
        user.key(Enter, true);
        user.key(Alt, true);
        user.key(Enter, false);
        QTest::qWait(ms);
        CHECK(target.pasted().isEmpty());
        CHECK_FALSE(target.keys().contains("down 55"));
        user.key(Alt, false);
    };
    holdAlt(600);
    CHECK(target.gets("alpha"));
    CHECK(user.told().isEmpty());
    QTest::qWait(1'200);
    holdAlt(2'000);
    CHECK(user.isTold({copiedPressCtrlV}));
    QTest::qWait(500);
    CHECK(target.pasted().isEmpty());
    CHECK_FALSE(target.keys().contains("down 55"));
}

TEST_CASE("Another program copies in between on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    const GnomeClip clip(shell, {"alpha"}, RunningClip::Real, inRussian);
    REQUIRE(user.hasHotkeys());
    GnomeTarget target(shell);
    user.quick();
    REQUIRE(user.sees(russianTitle));
    REQUIRE(target.becomesActive(false));
    target.forget();
    shell.ask("OnFocus", {target.name(), "copy", "somebody else's", 0});
    user.press({Enter});
    CHECK(user.isTold({"Не вставлено: буфер обмена изменила другая программа"}));
    CHECK(target.keys().isEmpty());
    CHECK(user.clipboard() == "somebody else's");
}

TEST_CASE("Paste combination is taken on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    const GnomeClip clip(shell, {"alpha"}, RunningClip::Real, inRussian);
    REQUIRE(user.hasHotkeys());
    GnomeTarget target(shell);
    REQUIRE(user.takes("<Control>v"));
    user.choose(target);
    CHECK(user.isTold({"Скопировано. Clip не может вставить: сочетание Ctrl+V занято в системе"}));
    CHECK(shell.ask("TakenPresses").value(0).toInt() == 0);
    CHECK(target.keys().isEmpty());
    CHECK(user.clipboard() == "alpha");
}

TEST_CASE("Target lost between the keys on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    const GnomeClip clip(shell, {"alpha"}, RunningClip::Real, inRussian);
    REQUIRE(user.hasHotkeys());
    GnomeWindow other(shell, editor);
    GnomeTarget target(shell);
    shell.ask("SetGap", {"400"});
    for (const char* key : {"down 37", "down 55"}) {
        INFO(key);
        target.activate();
        user.choose(target);
        REQUIRE(eventually([&] { return target.keys().contains(key); }));
        const qsizetype before = other.keys().size();
        shell.ask("Activate", {editor});
        REQUIRE(user.sees(GnomeWindow::title, 1'000));
        CHECK(eventually([&] { return user.held() == 0; }, 100));
        CHECK(target.keys().contains("down 55") == (QByteArray(key) == "down 55"));
        QTest::qWait(1'000); // longer than the rest of the sequence
        user.press({A});
        REQUIRE(eventually([&] { return other.keys().size() > before; }));
        CHECK(other.keys().sliced(before) == QByteArrayList{"a"});
    }
}

TEST_CASE("Clip ends between the keys on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    const GnomeClip clip(shell, {"alpha"}, RunningClip::Real, inRussian);
    REQUIRE(user.hasHotkeys());
    GnomeTarget target(shell);
    shell.ask("SetGap", {"400"});
    user.choose(target);
    REQUIRE(eventually([&] { return target.keys().contains("down 37"); }));
    CHECK(user.held() != 0);
    killProcess(clip.clips().value(0));
    CHECK(eventually([&] { return user.held() == 0 && target.keys().contains("up 37"); }, 1'000));
    QTest::qWait(1'000);
    CHECK_FALSE(target.keys().contains("down 55"));
    CHECK(target.pasted().isEmpty());
}

TEST_CASE("No titles leave the Shell")
{
    const GnomeShell shell;
    const User user(shell);
    const GnomeClip clip(shell, {"alpha"}, RunningClip::Real, inRussian);
    REQUIRE(user.hasHotkeys());
    GnomeTarget other(shell, {"--desktop-file", "org.example.other"});
    GnomeTarget target(shell);
    QProcess monitor;
    monitor.start("dbus-monitor", {"--session"});
    REQUIRE(eventually([&] { return monitor.bytesAvailable() > 0; }));
    // From here on the test asks for no title.
    other.activate();
    target.activate();
    user.quick();
    REQUIRE(target.becomesActive(false));
    QTest::qWait(500);
    user.press({Enter});
    CHECK(target.gets("alpha"));
    QTest::qWait(1'200);
    shell.ask("Workspace"); // the monitor sees it
    QByteArray messages;
    CHECK(eventually([&] { return (messages += monitor.readAll()).contains("member=Workspace"); }));
    for (const char* secret : {"Secret title", "org.clip.Window1", "org.clip.Desktop1", "ctrl-v"})
        CHECK_FALSE(messages.contains(secret));
    CHECK_FALSE(clip.errors().contains("Secret title"));
    monitor.kill();
    monitor.waitForFinished();
}

TEST_CASE("User goes on between choice and keys on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    const GnomeClip clip(shell, {"alpha"}, RunningClip::Real, inRussian);
    REQUIRE(user.hasHotkeys());
    user.setLayout("us");
    GnomeTarget target(shell);
    // The layout is switched: the keys go by their places.
    for (const char* layout : {"ru", "us", "ru", "us"}) {
        INFO(layout);
        user.choose(target);
        shell.ask("Layout", {layout});
        CHECK(target.gets("alpha"));
        CHECK(eventually([&] { return target.keys().contains("up 37"); }));
        CHECK(target.keys().join(' ').count("down") == 2);
        QTest::qWait(1'200);
    }
    // On a busy computer the look at the program's files can come too late: then Clip is not sure, and never wrong.
    CHECK(user.told().count(textUnsure) == user.told().size());
    // The main window is called: the entry arrives before, or it is told. No V is lost in a window of Clip.
    for (int i = 0; i < 5; ++i) {
        INFO(i);
        target.activate();
        const qsizetype told = user.told().size();
        user.choose(target);
        user.history();
        CHECK(eventually([&] { return user.isThere(mainTitle); })); // perhaps below the program, which may come after it
        CHECK(eventually([&] { return target.count("alpha") == 1 || user.told().size() > told; }));
        QTest::qWait(1'200);
        const QStringList words = user.told().mid(told);
        INFO(words.join(" | ").toStdString());
        CHECK(target.count("alpha") + words.size() >= 1);
        CHECK((target.count("alpha") == 0 || words.isEmpty() || words == QStringList{textUnsure}));
        shell.ask("Activate", {mainTitle});
        REQUIRE(user.sees(mainTitle));
        user.press({Alt, F4});
        REQUIRE(user.isGone("Clip"));
    }
}

namespace {

constexpr int proofMs = 1'200; // a little longer than Clip waits for the proof

} // namespace

TEST_CASE("Program ignores the paste on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    const GnomeClip clip(shell, {"alpha"}, RunningClip::Real, inRussian);
    REQUIRE(user.hasHotkeys());
    GnomeTarget target(shell, {"--takes", "nothing"});
    user.choose(target);
    REQUIRE(eventually([&] { return target.keys() == ctrlV; }));
    QTest::qWait(500);
    CHECK(user.told().isEmpty());
    CHECK(user.isTold({copiedPressCtrlV}));
    QTest::qWait(500);
    CHECK(target.keys() == ctrlV); // once only
    CHECK(user.told().size() == 1);
    CHECK(target.pasted().isEmpty());
}

TEST_CASE("Keyboard leaves the window after the keys")
{
    const GnomeShell shell;
    const User user(shell);
    const GnomeClip clip(shell, {"alpha"}, RunningClip::Real, inRussian);
    REQUIRE(user.hasHotkeys());
    const GnomeTarget::Kind kind = GENERATE(GnomeTarget::Wayland, GnomeTarget::X11);
    INFO((kind == GnomeTarget::X11 ? "X11" : "Wayland"));
    GnomeTarget other(shell, {"--desktop-file", "org.example.other"});
    GnomeTarget target(shell, {kind == GnomeTarget::X11 ? "--class" : "--desktop-file", "Example", "--takes", "nothing"}, kind);
    QStringList told;
    for (const int ms : {60, 500}) {
        INFO(ms);
        target.activate();
        target.forget();
        user.quick();
        REQUIRE(user.sees(russianTitle));
        shell.ask("AfterV", {other.name(), ms});
        user.press({Enter});
        told << (kind == GnomeTarget::X11 && ms == 60 ? textElsewhere : textUnsure);
        CHECK(user.isTold(told));
        QTest::qWait(1'200);
        CHECK(user.told() == told);
        CHECK(target.keys().contains("down 55"));
        CHECK(other.pasted().isEmpty());
    }
}

TEST_CASE("Late clipboard reader on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    const GnomeClip clip(shell, {"alpha"}, RunningClip::Real, inRussian);
    REQUIRE(user.hasHotkeys());
    QStringList told;
    for (const int ms : {100, 300}) {
        shell.ask("ReadLate", {ms});
        for (const char* takes : {"text", "nothing"}) {
            INFO(ms << " ms, takes " << takes);
            GnomeTarget target(shell, {"--takes", takes});
            user.choose(target);
            const bool isTaken = takes == QLatin1StringView("text");
            if (isTaken)
                CHECK(target.gets("alpha"));
            else
                told << copiedPressCtrlV;
            QTest::qWait(proofMs);
            CHECK(target.keys() == ctrlV);
            CHECK(target.count("alpha") == (isTaken ? 1 : 0));
            CHECK(user.isTold(told));
        }
    }
}

TEST_CASE("X11 program with and without a late reader")
{
    const GnomeShell shell;
    const User user(shell);
    const GnomeClip clip(shell, {"alpha"}, RunningClip::Real, inRussian + QStringList{"CLIP_TEST_TIMES=log=1"});
    REQUIRE(user.hasHotkeys());
    GnomeTarget modern(shell), old(shell, {"--class", "Example", "--takes", "text"}, GnomeTarget::X11);
    QStringList told;
    const auto pasteInto = [&](GnomeTarget& target) {
        target.activate();
        user.choose(target);
        CHECK(target.gets("alpha"));
        QTest::qWait(proofMs);
        CHECK(target.count("alpha") == 1);
        CHECK(target.keys() == ctrlV);
        INFO(user.told().join(" | ").toStdString() << "\n" << clip.errors().toStdString());
        CHECK(user.isTold(told));
    };
    told << textUnsure;
    pasteInto(old);
    pasteInto(modern);
    pasteInto(old);
    // Who reads only files late says nothing about texts.
    shell.ask("ReadFilesLate", {80});
    {
        const Offering offer({"--files", "file:///tmp/one"});
        REQUIRE(eventually([&] { return clip.titles().size() == 2; }));
    }
    user.history();
    REQUIRE(user.sees(mainTitle));
    user.press({Ctrl, C});
    REQUIRE(eventually([&] { return clip.errors().contains("late readers of files: 2"); }));
    user.press({Alt, F4});
    REQUIRE(user.isGone(mainTitle));
    shell.ask("ReadFilesLate", {0});
    {
        const Offering offer({"--text", "alpha"}); // the newest again
        REQUIRE(eventually([&] { return clip.titles().value(0) == "alpha"; }));
    }
    pasteInto(old);
    // A copy by Ctrl+C is as good for noticing somebody.
    shell.ask("ReadLate", {300});
    SECTION("noticed at a paste")
    {
        pasteInto(modern);
    }
    SECTION("noticed at a copy")
    {
        user.history();
        REQUIRE(user.sees(mainTitle));
        user.press({Ctrl, C});
        REQUIRE(eventually([&] { return user.clipboard() == "alpha"; }));
        QTest::qWait(proofMs);
    }
    told << textUnsure;
    pasteInto(old);
}

TEST_CASE("Files of the program cannot be looked at")
{
    const GnomeShell shell;
    const User user(shell);
    const bool isProtected = GENERATE(true, false); // else it takes too long
    INFO(isProtected);
    const GnomeClip clip(shell, {"alpha"}, RunningClip::Real, inRussian + (isProtected ? QStringList() : QStringList{"CLIP_TEST_TIMES=target-pipes=400"}));
    REQUIRE(user.hasHotkeys());
    GnomeTarget target(shell, isProtected ? QStringList{"--protected"} : QStringList());
    QStringList told;
    for (int i = 0; i < 2; ++i) {
        user.choose(target);
        CHECK(target.gets("alpha"));
        CHECK(user.isTold(told << textUnsure));
        QTest::qWait(proofMs);
        CHECK(target.count("alpha") == 1);
        CHECK(target.keys() == ctrlV);
    }
    CHECK(user.told() == told);
    CHECK(clip.errors().count("clip: paste into a program without a desktop entry: its open files cannot be read") == 1);
}

TEST_CASE("Hundred pastes on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    GnomeClip clip(shell, {}, RunningClip::Real, inRussian + QStringList{"CLIP_TEST_TIMES=log=1"});
    REQUIRE(user.hasHotkeys());
    GnomeTarget target(shell, {"--takes", "text"});
    QStringList lines;
    QList<double> heldMs; // the paste combination by Clip
    shell.ask("Timeline");
    for (int i = 1; i <= 100; ++i) {
        INFO(i);
        const QByteArray text = "text " + QByteArray::number(i);
        REQUIRE(clip.records(QString::fromLatin1(text)));
        user.choose(target);
        REQUIRE(target.gets(text));
        REQUIRE(target.becomesActive());
        REQUIRE(eventually([&] { return target.keys() == ctrlV; }));
        REQUIRE(target.pasted().size() == 1);
        REQUIRE(eventually([&] {
            lines << shell.ask("Timeline").value(0).toStringList();
            return lines.last().contains(" ungrab ");
        }));
        double since = 0;
        for (const QString& line : std::exchange(lines, {})) {
            if (line.contains(" grab "))
                since = line.section(' ', 0, 0).toDouble();
            else if (line.contains(" ungrab "))
                heldMs << line.section(' ', 0, 0).toDouble() - since;
        }
    }
    QTest::qWait(1'500);
    CHECK(target.pasted().size() == 1);
    CHECK(user.told().isEmpty());
    CHECK(clip.titles().size() == 100);

    // For the record: how long the looks into the files of the program took.
    QList<qint64> took;
    int found = 0;
    for (const QByteArray& line : clip.errors().split('\n')) {
        if (!line.startsWith("clip: look into "))
            continue;
        found += line.contains(": new pipe,");
        took << line.split(' ').value(line.count(' ') - 1).toLongLong();
    }
    REQUIRE_FALSE(took.isEmpty());
    std::ranges::sort(took);
    CHECK(found >= 100);
    std::ranges::sort(heldMs);
    CHECK(heldMs.size() == 100);
    WARN("combination held: median " << heldMs[heldMs.size() / 2] << " ms, longest " << heldMs.last() << " ms");
    WARN("looks: " << took.size() << ", with a new pipe: " << found << ", median " << took[took.size() / 2] << " us, longest " << took.last() << " us");
}

TEST_CASE("Large picture on GNOME is pasted")
{
    const GnomeShell shell;
    const User user(shell);
    const QByteArray picture = smallPicture();
    const QStringList copy{"--format", "image/png=" + escaped(picture), "--size", "60"};
    struct Seen { qint64 longestMs = 0, downMs = 0; };
    // How long the Shell needs for an answer and the modifiers are down, until the picture has arrived.
    const auto watch = [&](GnomeTarget& target) {
        Seen seen;
        QElapsedTimer whole, sinceDown;
        whole.start();
        while (target.pasted().isEmpty() && !whole.hasExpired(30'000)) {
            QElapsedTimer one;
            one.start();
            const bool isDown = user.held() != 0;
            seen.longestMs = std::max(seen.longestMs, one.elapsed());
            if (isDown && !sinceDown.isValid())
                sinceDown.start();
            if (!isDown && sinceDown.isValid() && seen.downMs == 0)
                seen.downMs = std::max<qint64>(sinceDown.elapsed(), 1);
        }
        CHECK(target.count(picture.leftJustified(60 * 1024 * 1024, ' ')) == 1);
        return seen;
    };
    // GNOME Shell passes the data on, and stands still when the program does not read: so it is measured by hand first.
    const QStringList slowNow{"--takes", "picture", "--slow", "5000"}, fastNow{"--takes", "picture"};
    Seen byHand[2];
    {
        const Offering offer(copy);
        QTest::qWait(1'000);
        for (const bool isSlow : {false, true}) {
            GnomeTarget target(shell, isSlow ? slowNow : fastNow);
            user.press({Ctrl, V});
            byHand[isSlow] = watch(target);
        }
    }
    GnomeClip clip(shell, {}, RunningClip::Real, inRussian);
    REQUIRE(user.hasHotkeys());
    {
        const Offering offer(copy);
        const bool isRecorded = eventually([&] { return clip.titles().size() == 1; }, 30'000);
        INFO(clip.errors().toStdString());
        REQUIRE(isRecorded);
    }
    for (const bool isSlow : {false, true}) {
        GnomeTarget target(shell, isSlow ? slowNow : fastNow);
        user.choose(target);
        const Seen seen = watch(target);
        WARN((isSlow ? "slow" : "fast") << " program: keys down for " << seen.downMs << " ms, longest answer of the Shell " << seen.longestMs << " ms, by hand "
                                        << byHand[isSlow].longestMs << " ms");
        CHECK(seen.downMs > 0); // seen at all; Ctrl goes down before V
        CHECK(seen.downMs <= 200);
        CHECK(seen.longestMs <= byHand[isSlow].longestMs + 500);
        if (!isSlow && byHand[isSlow].longestMs <= 200)
            CHECK(seen.longestMs <= 200);
        CHECK(eventually([&] { return target.keys() == ctrlV; }));
        QTest::qWait(proofMs);
        CHECK(target.pasted().size() == 1);
        CHECK(user.told().isEmpty());
    }
}

namespace {

const QString copyHint = QStringLiteral("копировать");

} // namespace

TEST_CASE("Paste from the main window on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    GnomeClip clip(shell, {"alpha"}, RunningClip::Quitting, inRussian);
    REQUIRE(user.hasHotkeys());
    GnomeTarget target(shell, {"--desktop-file", editor});
    for (int i = 0; i < 3; ++i) {
        INFO(i);
        user.history();
        REQUIRE(user.sees(mainTitle));
        CHECK(clip.says("enterHint", "вставить в «Invented Editor»"));
        REQUIRE(target.becomesActive(false));
        target.forget();
        user.press({Enter});
        CHECK(target.gets("alpha"));
        CHECK(user.isGone(mainTitle));
        CHECK(target.becomesActive());
        QTest::qWait(proofMs);
        CHECK(target.count("alpha") == 1);
        CHECK(target.keys() == ctrlV);
    }
    CHECK(user.told().isEmpty());
}

TEST_CASE("Key released between two windows on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    const GnomeClip clip(shell, {"alpha"}, RunningClip::Real, inRussian);
    REQUIRE(user.hasHotkeys());
    GnomeTarget target(shell, {"--desktop-file", editor, "--takes", "text"});
    for (const Code key : {Tab, Esc}) { // both act when they are pressed: the main window opens, the small one closes
        for (const int ms : {0, 2, 5, 10, 15, 20, 30, 50, 80, 150}) {
            INFO((key == Tab ? "Tab" : "Esc") << " for " << ms << " ms");
            target.activate();
            target.forget();
            user.quick();
            REQUIRE(user.sees(russianTitle));
            user.key(key, true);
            if (ms > 0)
                QTest::qWait(ms);
            user.key(key, false);
            if (key == Esc) {
                REQUIRE(user.isGone(russianTitle));
                user.history();
            }
            REQUIRE(user.sees(mainTitle));
            QTest::qWait(100);
            user.press({Enter});
            CHECK(target.gets("alpha"));
            REQUIRE(user.isGone(mainTitle));
            REQUIRE(eventually([&] { return target.keys().contains("up 37"); }));
            QTest::qWait(200);
        }
    }
}

TEST_CASE("Program closed under the main window on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    GnomeClip clip(shell, {"beta", "alpha"}, RunningClip::Quitting, inRussian);
    REQUIRE(user.hasHotkeys());
    GnomeTarget other(shell, {"--desktop-file", "org.example.other"});
    for (const QByteArray what : {"close", "minimise"}) {
        INFO(what.toStdString());
        GnomeTarget target(shell, {"--desktop-file", editor});
        user.history();
        REQUIRE(user.sees(mainTitle));
        REQUIRE(clip.says("enterHint", "вставить в «Invented Editor»"));
        other.forget();
        target.forget();
        target.write(what + '\n');
        CHECK(clip.says("enterHint", copyHint));
        shell.ask("Activate", {mainTitle}); // GNOME gives the keyboard to it or to the program below
        REQUIRE(user.sees(mainTitle));
        user.press({Enter});
        CHECK(clip.says("copied", "Скопировано")); // there is no program that keys could be named for
        CHECK(eventually([&] { return user.clipboard() == "alpha"; }));
        QTest::qWait(300);
        CHECK(user.activeTitle() == mainTitle);
        for (GnomeTarget* one : {&target, &other}) {
            CHECK_FALSE(one->keys().contains("down 55"));
            CHECK(one->pasted().isEmpty());
        }
        user.press({Alt, F4});
        REQUIRE(user.isGone(mainTitle));
    }
}

TEST_CASE("Quick paste without the extension")
{
    const GnomeShell shell;
    const User user(shell);
    GnomeClip clip(shell, {"alpha"}, RunningClip::Quitting, inRussian);
    REQUIRE(user.hasHotkeys());
    GnomeTarget target(shell);
    shell.switchExtension(false);
    REQUIRE(eventually([&] { return !user.hasHotkeys(100); }));
    clip.command({"--quick"});
    REQUIRE(eventually([&] { return shell.ask("Activate", {russianTitle}).value(0).toBool() && user.activeTitle() == russianTitle; }));
    CHECK(clip.says("quickEnter", copyHint));
    target.forget();
    user.press({Enter});
    CHECK(user.isTold({copiedPressCtrlV}));
    CHECK(eventually([&] { return user.clipboard() == "alpha"; }));
    clip.command(); // the main one
    REQUIRE(eventually([&] { return shell.ask("Activate", {mainTitle}).value(0).toBool() && user.activeTitle() == mainTitle; }));
    CHECK(clip.says("enterHint", copyHint));
    CHECK_FALSE(target.keys().contains("down 55"));
    CHECK(target.pasted().isEmpty());
}

TEST_CASE("Older extension without pasting")
{
    const GnomeShell shell({"CLIP_SHELL_OLDER=1"});
    const User user(shell);
    QElapsedTimer sinceStart;
    sinceStart.start();
    GnomeClip clip(shell, {"alpha"}, RunningClip::Quitting, inRussian); // so it is recorded
    GnomeTarget target(shell);
    const auto open = [&](const QStringList& command, const QString& title) {
        clip.command(command);
        REQUIRE(eventually([&] { return shell.ask("Activate", {title}).value(0).toBool() && user.activeTitle() == title; }));
    };
    open({}, mainTitle);
    QTest::qWait(static_cast<int>(std::max<qint64>(0, 8'000 - sinceStart.elapsed())));
    CHECK(clip.label("extensionOlder").isEmpty()); // the extension may still come
    CHECK(clip.says("extensionOlder", "Clip обновлён. Горячие клавиши и вставка заработают после следующего входа в систему. Запись продолжается.", 15'000));
    CHECK(clip.label("extension").isEmpty()); // no other trouble
    CHECK(clip.records("beta"));
    target.forget();
    open({"--quick"}, russianTitle);
    user.press({Enter});
    CHECK(user.isTold({copiedPressCtrlV}));
    CHECK(eventually([&] { return user.clipboard() == "beta"; }));
    CHECK_FALSE(target.keys().contains("down 55"));
    open({}, mainTitle);
    clip.click("extensionOlderDismiss");
    CHECK(clip.says("extensionOlder", {}));
}

TEST_CASE("Own copy lacks functions")
{
    const GnomeShell shell({"CLIP_SHELL_OLDER=1"});
    const User user(shell);
    GnomeClip clip(shell, {"alpha"}, RunningClip::Quitting, inRussian); // so it is recorded
    // For Clip the Shell's folder is one of the system, so this is the user's.
    const QString folder = clip.environment.value("XDG_DATA_HOME") + "/gnome-shell/extensions/clip@devlab.by";
    REQUIRE(QDir().mkpath(folder));
    REQUIRE(QFile::copy(shell.home() + "/data/gnome-shell/extensions/clip@devlab.by/metadata.json", folder + "/metadata.json"));
    clip.command();
    REQUIRE(eventually([&] { return shell.ask("Activate", {mainTitle}).value(0).toBool() && user.activeTitle() == mainTitle; }));
    CHECK(eventually([&] { return clip.label("extensionOlder").contains(folder); }, 20'000));
    CHECK_FALSE(clip.label("extensionOlder").contains("после следующего входа"));
    CHECK(clip.label("extension").isEmpty());
    CHECK(clip.records("beta"));
}

TEST_CASE("Extension turned on names the hotkeys")
{
    const GnomeShell shell({"CLIP_SHELL_OFF=1"});
    const User user(shell);
    const bool isOneTaken = GENERATE(false, true);
    INFO(isOneTaken);
    if (isOneTaken)
        REQUIRE(user.takes("<Control><Alt>h"));
    GnomeClip clip(shell, {}, RunningClip::Quitting, inRussian);
    const auto open = [&] {
        clip.command();
        REQUIRE(eventually([&] { return shell.ask("Activate", {mainTitle}).value(0).toBool() && user.activeTitle() == mainTitle; }));
    };
    open();
    REQUIRE(eventually([&] { return !clip.label("extension").isEmpty(); }, 15'000));
    clip.click("extensionButton");
    const QString ready = isOneTaken ? "Готово: Ctrl+Alt+V — быстрая вставка" : "Готово: Ctrl+Alt+V — быстрая вставка, Ctrl+Alt+H — вся история";
    CHECK(clip.says("hotkeysReady", ready, 10'000));
    user.press({Alt, F4});
    REQUIRE(user.isGone(mainTitle));
    open();
    CHECK(clip.label("hotkeysReady").isEmpty());

    clip.end();
    clip.start();
    open();
    REQUIRE(user.hasHotkeys());
    QTest::qWait(1'000);
    CHECK(clip.label("hotkeysReady").isEmpty());
    CHECK(clip.label("hotkeyTaken").isEmpty() != isOneTaken);
}

TEST_CASE("Plain paste command on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    GnomeClip clip(shell, {"alpha"}, RunningClip::Real, inRussian);
    REQUIRE(user.hasHotkeys());
    Offering offer({"--text", "bold words", "--html", "<b>bold words</b>"});
    GnomeTarget target(shell);
    target.forget();
    clip.command({"--paste-plain"});
    CHECK(user.isTold({"GNOME не даёт вставлять без оформления одной клавишей. Откройте Clip и нажмите Shift+Enter."}));
    QTest::qWait(500);
    CHECK(target.keys().isEmpty());
    CHECK(target.pasted().isEmpty());
    CHECK(offer.offers() == 1);
    user.press({Ctrl, V});
    CHECK(target.gets("<b>bold words</b>")); // the clipboard is as it was
}

TEST_CASE("Plain paste command names the right key")
{
    const bool isPlain = GENERATE(false, true);
    const GnomeShell shell;
    const User user(shell);
    GnomeClip clip(shell, {}, RunningClip::Real, inRussian + settingsWith(isPlain ? "formatting=leave" : "formatting=keep"));
    clip.command({"--paste-plain"});
    CHECK(user.isTold({QString("GNOME не даёт вставлять без оформления одной клавишей. Откройте Clip и нажмите %1.").arg(isPlain ? "Enter" : "Shift+Enter")}));
}

TEST_CASE("Only copying on GNOME names the keys of the terminal")
{
    const GnomeShell shell;
    const User user(shell);
    GnomeClip clip(shell, {"alpha"}, RunningClip::Quitting, inRussian + settingsWith("choice=copy"));
    REQUIRE(user.hasHotkeys());
    GnomeTarget target(shell, {"--desktop-file", "org.gnome.Ptyxis", "--insert"});
    target.forget();
    user.press({Ctrl, Alt, V});
    REQUIRE(user.sees(russianTitle));
    CHECK(clip.says("quickEnter", copyHint));
    user.press({Enter});
    CHECK(user.isTold({"Скопировано. Нажмите Ctrl+Shift+Insert"}));
    CHECK(eventually([&] { return user.clipboard() == "alpha"; }));
    QTest::qWait(300);
    CHECK_FALSE(target.keys().contains("down 118"));
    CHECK(target.pasted().isEmpty());
}

TEST_CASE("Copy keys held on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    const GnomeClip clip(shell, {"alpha", "beta"}, RunningClip::Real, inRussian);
    REQUIRE(user.hasHotkeys());
    for (const auto kind : {GnomeTarget::Wayland, GnomeTarget::X11}) {
        GnomeTarget target(shell, kind == GnomeTarget::X11 ? QStringList{"--class", "Example"} : QStringList(), kind);
        for (const char* layout : {"us", "ru"}) {
            user.setLayout(layout);
            for (const auto& [first, second] : {std::pair(Ctrl, C), std::pair(C, Ctrl)}) {
                INFO((kind == GnomeTarget::X11 ? "X11, " : "Wayland, ") << layout << (first == Ctrl ? ", Ctrl" : ", C") << " released first");
                const auto told = user.told().size();
                user.quick();
                REQUIRE(user.sees(russianTitle));
                REQUIRE(target.becomesActive(false));
                target.forget();
                user.type({Down});
                user.key(Ctrl, true);
                user.key(C, true);
                QTest::qWait(2'000);
                CHECK(user.activeTitle() == russianTitle);
                user.key(first, false);
                QTest::qWait(600);
                CHECK(user.activeTitle() == russianTitle);
                user.key(second, false);
                CHECK(target.becomesActive());
                CHECK(eventually([&] { return user.told().size() == told + 1; }));
                QTest::qWait(500);
                CHECK(target.keys().isEmpty());
                CHECK(target.pasted().isEmpty());
                CHECK(user.clipboard() == "alpha");
            }
        }
    }
    CHECK(user.told().contains(copiedPressCtrlV));
}

TEST_CASE("Without formatting by default on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    GnomeClip clip(shell, {}, RunningClip::Real, inRussian + settingsWith("formatting=leave"));
    {
        const Offering offer({"--text", "bold words", "--html", "<b>bold words</b>"});
        REQUIRE(eventually([&] { return clip.titles().size() == 1; }));
    }
    REQUIRE(user.hasHotkeys());
    GnomeTarget target(shell);
    user.choose(target);
    CHECK(target.gets("bold words"));
    CHECK(target.becomesActive());
    QTest::qWait(1'200); // longer than the wait for the proof
    user.choose(target, {Shift, Enter});
    CHECK(target.gets("<b>bold words</b>"));
    CHECK(user.told().isEmpty());
}

TEST_CASE("Settings come forward on GNOME")
{
    const GnomeShell shell;
    const User user(shell);
    GnomeClip clip(shell, {}, RunningClip::Real, inRussian);
    REQUIRE(user.hasHotkeys());
    GnomeTarget target(shell);
    for (int round = 0; round < 2; ++round) { // opened, then behind the other window
        INFO(round);
        clip.command({"--settings"});
        CHECK(user.sees("Clip — настройки — Clip"));
        target.activate();
    }
}
