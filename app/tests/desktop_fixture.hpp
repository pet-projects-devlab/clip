#pragma once

#include "helpers.hpp"
#include "kwin.hpp"
#include "printing.hpp"
#include "running_clip.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeySequence>

#include <xcb/xcb.h>
#include <xcb/xtest.h>

#include <memory>

// The real programs on a desktop: headless KWin, or X11 with openbox.
namespace clip::test {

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
    // As a taskbar asks for it.
    void activate(qint64 pid, const QByteArray& title)
    {
        const xcb_window_t root = xcb_setup_roots_iterator(xcb_get_setup(m_connection)).data->root;
        for (const quint32 window : numbers(root, "_NET_CLIENT_LIST")) {
            if (numbers(window, "_NET_WM_PID").value(0) != pid || (!title.isEmpty() && bytes(window, "_NET_WM_NAME") != title))
                continue;
            xcb_client_message_event_t event{};
            event.response_type = XCB_CLIENT_MESSAGE;
            event.format = 32;
            event.window = window;
            event.type = atom("_NET_ACTIVE_WINDOW");
            event.data.data32[0] = 2;
            event.data.data32[1] = now(root); // without it a window that got the keyboard later keeps it
            xcb_send_event(m_connection, 0, root, XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY | XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT,
                           reinterpret_cast<const char*>(&event));
            // The server has it before this connection ends.
            (void)answer(xcb_get_input_focus_reply(m_connection, xcb_get_input_focus(m_connection), nullptr));
            return;
        }
        FAIL("no window to activate");
    }

    void releaseKeys()
    {
        const auto keys = answer(xcb_query_keymap_reply(m_connection, xcb_query_keymap(m_connection), nullptr));
        for (unsigned code = 8; keys && code < 256; ++code) {
            if (keys->keys[code / 8] & (1U << (code % 8)))
                xcb_test_fake_input(m_connection, XCB_KEY_RELEASE, static_cast<quint8>(code), XCB_CURRENT_TIME, XCB_NONE, 0, 0, 0);
        }
        (void)answer(xcb_get_input_focus_reply(m_connection, xcb_get_input_focus(m_connection), nullptr)); // the server has it
    }

private:
    // The time of the X server.
    xcb_timestamp_t now(xcb_window_t root)
    {
        const xcb_window_t window = xcb_generate_id(m_connection);
        const quint32 wanted = XCB_EVENT_MASK_PROPERTY_CHANGE;
        xcb_create_window(m_connection, 0, window, root, 0, 0, 1, 1, 0, XCB_WINDOW_CLASS_INPUT_ONLY, XCB_COPY_FROM_PARENT, XCB_CW_EVENT_MASK, &wanted);
        xcb_change_property(m_connection, XCB_PROP_MODE_REPLACE, window, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8, 1, "x");
        xcb_flush(m_connection);
        while (const auto event = answer(xcb_wait_for_event(m_connection))) {
            if ((event->response_type & 0x7f) == XCB_PROPERTY_NOTIFY)
                return reinterpret_cast<const xcb_property_notify_event_t*>(event.get())->time;
        }
        return XCB_CURRENT_TIME;
    }
    QByteArray bytes(xcb_window_t window, const char* property)
    {
        const auto reply = answer(xcb_get_property_reply(m_connection, xcb_get_property(m_connection, 0, window, atom(property), XCB_ATOM_ANY, 0, 1'000), nullptr));
        if (!reply)
            return {};
        return {static_cast<const char*>(xcb_get_property_value(reply.get())), xcb_get_property_value_length(reply.get())};
    }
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

// Sets a combination of Clip as the page of Plasma's settings does it. Plasma tells Clip.
inline void setInPlasma(const QString& action, const QKeySequence& keys, const QString& component = "org.clip.Clip")
{
    QDBusMessage call = QDBusMessage::createMethodCall("org.kde.kglobalaccel", "/kglobalaccel", "org.kde.KGlobalAccel", "setForeignShortcut");
    call << QStringList{component, action, component, action} << QVariant::fromValue(QList<int>{keys.isEmpty() ? 0 : keys[0].toCombined()});
    const QDBusMessage answer = QDBusConnection::sessionBus().call(call);
    INFO(answer.errorMessage().toStdString());
    REQUIRE(answer.type() == QDBusMessage::ReplyMessage);
}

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
        if (!isWayland)
            X11Windows().releaseKeys(); // a Clip that is ended in the middle of a paste leaves them down for the next test
        for (QProcess* process : {&manager, &screen}) {
            process->terminate();
            process->waitForFinished(3'000);
        }
        if (before)
            qputenv("DISPLAY", *before);
    }
    QStringList session() const
    {
        // On KDE the first copy soon after a login is kept out.
        return isWayland ? QStringList{"QT_QPA_PLATFORM=wayland", "XDG_CURRENT_DESKTOP=KDE", "CLIP_TEST_TIMES=login=1"}
                         : QStringList{"QT_QPA_PLATFORM=xcb", "XDG_CURRENT_DESKTOP="};
    }
    // Keeps the thread that does KWin's work busy for so long, as a hanging driver does. The threads beside it go on.
    void hang(int ms)
    {
        Told told;
        const QByteArray script = "callDBus('org.clip.Told', '/told', 'org.clip.Told', 'tell', 'hangs');"
                                  "const end = Date.now() + " + QByteArray::number(ms) + "; while (Date.now() < end) {}";
        kwin->begin(script, QStringLiteral("hang-%1").arg(++scripts));
        REQUIRE(eventually([&] { return told.words.has_value(); }));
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
    // Of a program that may also be one of X11 in KWin. Without a title it is any of its windows.
    void activate(qint64 pid, const QByteArray& title = {})
    {
        if (!isWayland) {
            X11Windows().activate(pid, title);
            return;
        }
        kwin->run("for (const w of workspace.windowList()) if (w.pid == " + QByteArray::number(pid) + (title.isEmpty() ? "" : " && w.caption == '" + title + "'")
                  + ") workspace.activeWindow = w;", QStringLiteral("pid-%1").arg(++scripts));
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
    // `more`: further variables; the later one of two counts.
    QuickClip(Desktop& desktop, const QStringList& texts, const QStringList& more = {}) : RunningClip(Real, desktop.session() + more), m_desktop(desktop)
    {
        if (desktop.isWayland)
            QTest::qWait(1'000); // until the recorder has begun: what is on the clipboard then is from before the login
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
        INFO(second.readAllStandardError().toStdString());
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

} // namespace clip::test
