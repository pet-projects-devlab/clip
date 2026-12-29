#pragma once

#include "recording_fixture.hpp"
#include "running_clip.hpp"

#include <QDir>
#include <QTemporaryDir>

#include <memory>

#include <xcb/xcb.h>

// Programs with windows, and what tells which of them is active.
namespace clip::test {

// A desktop entry in the folder of this test program's user.
class Installed {
public:
    explicit Installed(const QString& id, const QString& windowClass = {})
    {
        const QString folder = qEnvironmentVariable("XDG_DATA_HOME") + "/applications";
        QDir().mkpath(folder);
        m_file.setFileName(folder + '/' + id + ".desktop");
        REQUIRE(m_file.open(QIODevice::WriteOnly));
        m_file.write("[Desktop Entry]\nType=Application\nName=" + nameOf(id).toUtf8() + "\n");
        if (!windowClass.isEmpty())
            m_file.write("StartupWMClass=" + windowClass.toUtf8() + "\n");
        m_file.close();
        m_program = {id, nameOf(id)};
    }
    ~Installed() { m_file.remove(); }
    operator Program() const { return m_program; }

private:
    static QString nameOf(const QString& id) { return "Program " + id.section('.', -1); }
    QFile m_file;
    Program m_program;
};

// An invented Mono that runs this program with a password among its arguments. It is clip-offer under these names.
class MonoProgram {
public:
    static constexpr const char* password = "pw-7f3a";
    explicit MonoProgram(const QString& name = "KeePass") : m_name(name) { REQUIRE(QFile::copy(QStringLiteral(CLIP_OFFER), path())); }
    QString path() const { return m_folder.filePath("mono-sgen"); }
    QStringList options(const QStringList& more) const
    {
        return QStringList{m_folder.filePath(m_name + ".exe"), QStringLiteral("-pw:") + password} + more;
    }

private:
    const QString m_name;
    QTemporaryDir m_folder;
};

// Its class is its title, as with Mono.
inline QStringList titledWindow(const QString& title, const QString& text)
{
    return {"--window", title, "--window-title", title, "--text", text, "--on-key"};
}

inline QStringList window(const QString& id, const QString& text)
{
    return {"--window", id, "--text", text, "--on-key"};
}

// The recorder gets the program only after the copy has reached clip's store.
inline std::optional<Program> programOf(const ClipRecording& reading, const QString& title)
{
    REQUIRE(eventually([&] { return reading.titles().value(0) == title; }));
    return reading.newest().summary.program;
}

// A bus of its own with a KWin that can be stopped.
class StoppableKWin {
public:
    explicit StoppableKWin(const QString& active) : m_before(qgetenv("DBUS_SESSION_BUS_ADDRESS"))
    {
        m_bus.start("dbus-daemon", {"--session", "--nofork", "--print-address"});
        REQUIRE(eventually([&] { return m_bus.canReadLine(); }));
        qputenv("DBUS_SESSION_BUS_ADDRESS", m_bus.readLine().trimmed());
        m_process.start(PLAYED_KWIN, {active});
        REQUIRE(says("ready"));
        qputenv("CLIP_TEST_TIMES", "compositor=" + QByteArray::number(m_process.processId()));
    }
    ~StoppableKWin()
    {
        qputenv("DBUS_SESSION_BUS_ADDRESS", m_before);
        qunsetenv("CLIP_TEST_TIMES");
        for (QProcess* process : {&m_process, &m_bus}) {
            process->kill();
            process->waitForFinished();
        }
    }
    [[nodiscard]] bool says(const QByteArray& line)
    {
        return eventually([&] { m_said += m_process.readAll(); return m_said.contains(line); });
    }
    void stop() const { killProcess(m_process.processId(), SIGSTOP); }
    void goOn() const { killProcess(m_process.processId(), SIGCONT); }
    qint64 pid() const { return m_process.processId(); }

private:
    const QByteArray m_before;
    QProcess m_bus;
    QProcess m_process;
    QByteArray m_said;
};

template <class Reply> std::unique_ptr<Reply, decltype(&std::free)> owned(Reply* reply)
{
    return {reply, &std::free};
}

// A program of its own for the X server.
class X11Client {
public:
    X11Client() { REQUIRE(xcb_connection_has_error(x) == 0); }
    ~X11Client() { xcb_disconnect(x); }
    X11Client(const X11Client&) = delete;
    X11Client& operator=(const X11Client&) = delete;

    xcb_atom_t atom(const QByteArray& name) const
    {
        return owned(xcb_intern_atom_reply(x, xcb_intern_atom(x, 0, static_cast<uint16_t>(name.size()), name.constData()), nullptr))->atom;
    }
    // Never shown, so no window manager knows it.
    xcb_window_t window() const
    {
        const xcb_window_t id = xcb_generate_id(x);
        xcb_create_window(x, XCB_COPY_FROM_PARENT, id, root, 0, 0, 1, 1, 0, XCB_WINDOW_CLASS_INPUT_ONLY, XCB_COPY_FROM_PARENT, 0, nullptr);
        return finish(id);
    }
    void set(xcb_window_t window, const QByteArray& property, const QByteArray& text) const
    {
        xcb_change_property(x, XCB_PROP_MODE_REPLACE, window, atom(property), atom("UTF8_STRING"), 8, static_cast<uint32_t>(text.size()), text.constData());
        finish(0);
    }
    void set(xcb_window_t window, const QByteArray& property, xcb_atom_t type, uint32_t value) const
    {
        xcb_change_property(x, XCB_PROP_MODE_REPLACE, window, atom(property), type, 32, 1, &value);
        finish(0);
    }
    QList<uint32_t> numbers(xcb_window_t window, const QByteArray& property) const
    {
        const auto reply = owned(xcb_get_property_reply(x, xcb_get_property(x, 0, window, atom(property), XCB_ATOM_ANY, 0, 1'000), nullptr));
        const auto* first = static_cast<const uint32_t*>(xcb_get_property_value(reply.get()));
        return reply->format == 32 ? QList<uint32_t>(first, first + reply->value_len) : QList<uint32_t>();
    }
    uint32_t finish(uint32_t value) const // when the server has done everything
    {
        owned(xcb_get_input_focus_reply(x, xcb_get_input_focus(x), nullptr));
        return value;
    }
    // Asks the window manager, as a task bar does.
    void activate(const QByteArray& windowClass) const
    {
        const auto find = [&] {
            for (const uint32_t window : numbers(root, "_NET_CLIENT_LIST")) {
                const auto reply = owned(xcb_get_property_reply(x, xcb_get_property(x, 0, window, XCB_ATOM_WM_CLASS, XCB_ATOM_ANY, 0, 100), nullptr));
                if (QByteArray(static_cast<const char*>(xcb_get_property_value(reply.get())), xcb_get_property_value_length(reply.get())).contains(windowClass))
                    return window;
            }
            return uint32_t(XCB_NONE);
        };
        REQUIRE(eventually([&] { return find() != XCB_NONE; }));
        xcb_client_message_event_t message{};
        message.response_type = XCB_CLIENT_MESSAGE;
        message.format = 32;
        message.window = find();
        message.type = atom("_NET_ACTIVE_WINDOW");
        message.data.data32[0] = 2;
        xcb_send_event(x, 0, root, XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY, reinterpret_cast<const char*>(&message));
        finish(0);
        REQUIRE(eventually([&] { return numbers(root, "_NET_ACTIVE_WINDOW") == QList<uint32_t>{message.window}; }));
    }

    xcb_connection_t* const x = xcb_connect(nullptr, nullptr);
    const xcb_window_t root = xcb_setup_roots_iterator(xcb_get_setup(x)).data->root;
};

inline void copyWith(const X11Client& program)
{
    xcb_set_selection_owner(program.x, program.window(), program.atom("CLIPBOARD"), XCB_CURRENT_TIME);
    program.finish(0);
}

// Says that it is the window manager, and takes the clipboard of the X11 programs as KWin does after each copy of a Wayland program.
class Manager {
public:
    Manager() { m_program.set(m_program.root, name, XCB_ATOM_WINDOW, m_program.window()); }
    ~Manager()
    {
        xcb_delete_property(m_program.x, m_program.root, m_program.atom(name));
        m_program.finish(0);
    }
    void copy() const { copyWith(m_program); }

private:
    static constexpr const char* name = "_NET_SUPPORTING_WM_CHECK";
    X11Client m_program;
};

} // namespace clip::test
