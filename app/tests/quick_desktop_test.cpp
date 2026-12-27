#include "helpers.hpp"
#include "kwin.hpp"
#include "quick_place.hpp"
#include "running_clip.hpp"

#include <QDBusConnectionInterface>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <xcb/xcb.h>

#include <memory>

using namespace clip;
using namespace clip::test;

namespace {

// What a window looks like from outside.
struct Seen {
    QRect frame;
    bool isActive = false;
    bool isInTaskbar = false;
    bool isAbove = false;
};

// Takes what a script in KWin says.
class Told : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.clip.Told")
public:
    Told()
    {
        QDBusConnection::sessionBus().registerService("org.clip.Told");
        QDBusConnection::sessionBus().registerObject("/told", this, QDBusConnection::ExportAllSlots);
    }
    ~Told() { QDBusConnection::sessionBus().unregisterObject("/told"); }
    std::optional<QByteArray> words;

public slots:
    void tell(const QString& said) { words = said.toUtf8(); }
};

// The windows on a display of X11, as every program can ask for them.
class X11Windows {
public:
    X11Windows() : m_connection(xcb_connect(nullptr, nullptr)) { REQUIRE(xcb_connection_has_error(m_connection) == 0); }
    ~X11Windows() { xcb_disconnect(m_connection); }
    QList<Seen> of(qint64 pid)
    {
        const xcb_window_t root = xcb_setup_roots_iterator(xcb_get_setup(m_connection)).data->root;
        const quint32 active = numbers(root, "_NET_ACTIVE_WINDOW").value(0);
        QList<Seen> result;
        for (const quint32 window : numbers(root, "_NET_CLIENT_LIST")) {
            if (numbers(window, "_NET_WM_PID").value(0) != pid)
                continue;
            const auto size = answer(xcb_get_geometry_reply(m_connection, xcb_get_geometry(m_connection, window), nullptr));
            const auto place = answer(xcb_translate_coordinates_reply(m_connection, xcb_translate_coordinates(m_connection, window, root, 0, 0), nullptr));
            if (!size || !place)
                continue;
            const QList<quint32> state = numbers(window, "_NET_WM_STATE");
            result << Seen{QRect(place->dst_x, place->dst_y, size->width, size->height), window == active,
                           !state.contains(atom("_NET_WM_STATE_SKIP_TASKBAR")), state.contains(atom("_NET_WM_STATE_ABOVE"))};
        }
        return result;
    }

private:
    template <class T>
    static std::unique_ptr<T, decltype(&std::free)> answer(T* reply) { return {reply, &std::free}; }
    xcb_atom_t atom(const char* name)
    {
        const auto reply = answer(xcb_intern_atom_reply(m_connection, xcb_intern_atom(m_connection, 0, static_cast<quint16>(strlen(name)), name), nullptr));
        return reply ? reply->atom : 0;
    }
    QList<quint32> numbers(xcb_window_t window, const char* property)
    {
        const auto reply = answer(xcb_get_property_reply(m_connection, xcb_get_property(m_connection, 0, window, atom(property), XCB_ATOM_ANY, 0, 1'000), nullptr));
        if (!reply || reply->format != 32)
            return {};
        const auto* first = static_cast<const quint32*>(xcb_get_property_value(reply.get()));
        return {first, first + xcb_get_property_value_length(reply.get()) / 4};
    }
    xcb_connection_t* m_connection;
};

// Where a test runs: headless KWin as in Plasma, or X11 with openbox: the display of the tests, or one of another size.
struct Desktop {
    explicit Desktop(bool isWayland, const KWin::Options& options = {}) : isWayland(isWayland)
    {
        if (isWayland) {
            kwin = std::make_unique<KWin>(options);
        } else if (options.size != KWin::Options().size) {
            before = qgetenv("DISPLAY");
            screen.start("Xvfb", {"-displayfd", "1", "-ac", "-screen", "0", QString("%1x%2x24").arg(options.size.width()).arg(options.size.height())});
            REQUIRE(eventually([&] { return screen.canReadLine(); }));
            qputenv("DISPLAY", ':' + screen.readLine().trimmed());
            manager.start("openbox", {"--sm-disable"});
            REQUIRE(manager.waitForStarted());
            QTest::qWait(500);
        }
    }
    ~Desktop()
    {
        for (QProcess* process : {&manager, &screen}) {
            process->terminate();
            process->waitForFinished(3'000);
        }
        if (before)
            qputenv("DISPLAY", *before);
    }
    QStringList session() const
    {
        return isWayland ? QStringList{"QT_QPA_PLATFORM=wayland", "XDG_CURRENT_DESKTOP=KDE"} : QStringList{"QT_QPA_PLATFORM=xcb", "XDG_CURRENT_DESKTOP="};
    }
    QList<Seen> windowsOf(qint64 pid)
    {
        if (!isWayland)
            return X11Windows().of(pid);
        Told told;
        kwin->run("const all = workspace.windowList().filter(w => w.pid == " + QByteArray::number(pid) + ").map(w => ({x: w.frameGeometry.x, "
                  "y: w.frameGeometry.y, width: w.frameGeometry.width, height: w.frameGeometry.height, active: w.active, "
                  "taskbar: w.normalWindow && !w.skipTaskbar, above: workspace.stackingOrder.indexOf(w) == workspace.stackingOrder.length - 1}));"
                  "callDBus('org.clip.Told', '/told', 'org.clip.Told', 'tell', JSON.stringify(all));", QStringLiteral("windows-%1").arg(++scripts));
        REQUIRE(eventually([&] { return told.words.has_value(); }));
        QList<Seen> result;
        for (const QJsonValue& value : QJsonDocument::fromJson(*told.words).array()) {
            const QJsonObject one = value.toObject();
            result << Seen{QRectF(one["x"].toDouble(), one["y"].toDouble(), one["width"].toDouble(), one["height"].toDouble()).toRect(),
                           one["active"].toBool(), one["taskbar"].toBool(), one["above"].toBool()};
        }
        return result;
    }
    void press(QStringList keys) const
    {
        if (!isWayland)
            keys.prepend("--x11");
        OtherProgram program(CLIP_KEYS, keys);
        const int code = program.wait(20'000);
        INFO(program.errors().toStdString());
        REQUIRE(code == 0);
    }
    const bool isWayland;
    std::unique_ptr<KWin> kwin;
    QProcess screen, manager;
    std::optional<QByteArray> before;
    int scripts = 0;
};

// The real Clip with some entries, and its command for the small window.
class QuickClip : public RunningClip {
public:
    QuickClip(Desktop& desktop, const QStringList& texts) : RunningClip(Real, desktop.session()), m_desktop(desktop)
    {
        for (const QString& text : texts)
            REQUIRE(records(text));
        CHECK(windows().isEmpty());
    }
    void command(const QStringList& arguments = {"--quick"})
    {
        QProcess second;
        second.setProcessEnvironment(environment);
        second.start(clipProgram(), arguments);
        REQUIRE(eventually([&] { return second.state() == QProcess::NotRunning; }, 10'000));
        CHECK(second.exitCode() == 0);
    }
    QList<Seen> windows() { return m_desktop.windowsOf(clips().value(0)); }
    [[nodiscard]] bool isOpen(bool open = true)
    {
        return eventually([&] { return windows().size() == (open ? 1 : 0); });
    }

private:
    Desktop& m_desktop;
};

// Another program: a window with a field for text.
class Field : public OtherProgram {
public:
    explicit Field(const Desktop& desktop, const QString& id = QStringLiteral("org.example.field"))
        : OtherProgram(thisProgram(), {"--field", id})
    {
        if (desktop.isWayland) {
            waitForOutputOrTime();
            desktop.kwin->activate(id.toUtf8(), 200);
        }
        REQUIRE(eventually([&] { return isActive(); }, 10'000));
    }
    bool isActive() { return last({"active", "inactive"}) == "active"; }
    [[nodiscard]] bool becomesActive(bool active = true)
    {
        return eventually([&] { return isActive() == active; });
    }
    [[nodiscard]] bool gets(const QString& expected)
    {
        return eventually([&] { return text() == expected; });
    }
    qsizetype enters() { return (void)isActive(), m_said.split('\n').count("enter"); }
    QString text()
    {
        const QByteArray line = last({"text"});
        return QString::fromUtf8(line.sliced(std::min<qsizetype>(line.size(), 5)));
    }

private:
    void waitForOutputOrTime() { (void)eventually([&] { return isActive(); }, 3'000); }
    QByteArray last(const QByteArrayList& words)
    {
        m_said += output();
        const QByteArrayList lines = m_said.split('\n');
        for (qsizetype i = lines.size() - 2; i >= 0; --i) { // behind the last end of a line may be a half one
            if (words.contains(lines[i].split(' ').first()))
                return lines[i];
        }
        return {};
    }
    QByteArray m_said;
};

} // namespace

TEST_CASE("Opens over the active program")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    QuickClip clip(desktop, {"beta", "alpha", "gamma"});
    Field field(desktop);
    clip.command();
    REQUIRE(field.becomesActive(false));
    desktop.press({"b", "e", "t"}); // at once
    const QList<Seen> windows = clip.windows();
    REQUIRE(windows.size() == 1);
    const Seen quick = windows.first();
    const QSize screen = isWayland ? KWin::Options().size : QGuiApplication::primaryScreen()->size();
    const QPoint off = quick.frame.center() - QRect({}, screen).center();
    CHECK(std::abs(off.x()) <= 1);
    CHECK(std::abs(off.y()) <= 1);
    CHECK_FALSE(quick.isInTaskbar);
    CHECK(quick.isAbove);
    // The letters are in its search: Enter chooses what they find.
    desktop.press({"enter"});
    REQUIRE(clip.isOpen(false));
    REQUIRE(field.becomesActive());
    desktop.press({"ctrl+v"});
    CHECK(field.gets("beta"));
    CHECK(clip.has({"gamma", "alpha", "beta"})); // not recorded again
}

TEST_CASE("Second screen and small screen")
{
    SECTION("the active window is on the second screen of KDE Wayland")
    {
        Desktop desktop(true, {.screens = 2});
        QuickClip clip(desktop, {"alpha"});
        Field field(desktop);
        desktop.kwin->run("const w = workspace.activeWindow; workspace.sendClientToScreen(w, workspace.screens[1]); workspace.activeWindow = w;", "move");
        QTest::qWait(300);
        const QRect second(1024, 0, 1024, 768);
        clip.command();
        REQUIRE(field.becomesActive(false));
        const QList<Seen> windows = clip.windows();
        REQUIRE(windows.size() == 1);
        CHECK((windows.first().frame.center() - second.center()).manhattanLength() <= 2);
    }
    SECTION("the screen is low")
    {
        const bool isWayland = GENERATE(true, false);
        INFO((isWayland ? "KWin" : "X11"));
        const QSize size(800, 480);
        Desktop desktop(isWayland, {.size = size});
        QuickClip clip(desktop, {"alpha"});
        clip.command();
        REQUIRE(clip.isOpen());
        const QRect frame = clip.windows().first().frame;
        INFO(frame.x() << ' ' << frame.y() << ' ' << frame.width() << ' ' << frame.height());
        CHECK(QRect({}, size).contains(frame));
        CHECK(frame.height() > 300);
        CHECK((frame.center() - QRect({}, size).center()).manhattanLength() <= 2);
    }
    SECTION("the screen of a window on X11")
    {
        const QList<QRect> screens{{0, 0, 1920, 1080}, {1920, 0, 2560, 1440}};
        CHECK(app::QuickPlace::screenOf({100, 100, 500, 500}, screens) == 0);
        CHECK(app::QuickPlace::screenOf({1800, 100, 500, 500}, screens) == 1);
        CHECK(app::QuickPlace::screenOf({-3000, 100, 500, 500}, screens) == -1);
    }
}

TEST_CASE("Keyboard returns to the program")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    QuickClip clip(desktop, {"alpha", "beta"});
    Field field(desktop);
    for (const char* key : {"esc", "enter"}) {
        INFO(key);
        clip.command();
        REQUIRE(field.becomesActive(false));
        desktop.press({key});
        REQUIRE(field.becomesActive());
        CHECK(clip.windows().isEmpty());
        desktop.press({"x"});
    }
    CHECK(field.gets("xx"));
    CHECK(field.enters() == 0);
    // Tab: the main window comes instead, with the keyboard.
    clip.command();
    REQUIRE(field.becomesActive(false));
    desktop.press({"a", "l", "tab"});
    REQUIRE(eventually([&] {
        const QList<Seen> windows = clip.windows();
        return windows.size() == 1 && windows.first().isInTaskbar && windows.first().isActive;
    }));
}

TEST_CASE("Key held after the choice")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    QuickClip clip(desktop, {"alpha", "beta"});
    Field field(desktop);
    clip.command();
    REQUIRE(field.becomesActive(false));
    OtherProgram keys(CLIP_KEYS, (isWayland ? QStringList() : QStringList{"--x11"}) + QStringList{"down:enter", "wait:2000", "up:enter"});
    QTest::qWait(1'200);
    CHECK_FALSE(field.isActive());
    CHECK(clip.windows().size() == 1);
    REQUIRE(keys.wait() == 0);
    REQUIRE(field.becomesActive());
    QTest::qWait(300);
    CHECK(field.enters() == 0);
    CHECK(field.text().isEmpty());
    desktop.press({"ctrl+v"});
    CHECK(field.gets("beta"));
}

TEST_CASE("Test keys arrive")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    const Desktop desktop(isWayland, {.hasShortcuts = true});
    if (isWayland)
        CHECK(eventually([] { return QDBusConnection::sessionBus().interface()->isServiceRegistered("org.kde.kglobalaccel").value(); }));
    Field field(desktop);
    desktop.press({"a", "shift+b", "down:c", "wait:50", "up:c", "1"});
    CHECK(eventually([&] { return field.text() == u"aBc1"; }));
    CHECK(field.text() == u"aBc1");
}

#include "quick_desktop_test.moc"
