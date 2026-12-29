#pragma once

#include "offer.hpp"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDir>

#include <map>
#include <optional>

namespace clip::test {

// GNOME Shell without a screen, with Clip's extension. While it lives, this process and the programs it starts belong to
// its session: Wayland, X11 through Xwayland, the session bus and the folders.
class GnomeShell {
public:
    // `variables` as NAME=value, for run-shell.sh.
    explicit GnomeShell(const QStringList& variables = {})
    {
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        for (const QString& variable : variables)
            environment.insert(variable.section('=', 0, 0), variable.section('=', 1));
        m_process.setProcessEnvironment(environment);
        m_process.setProcessChannelMode(QProcess::MergedChannels);
        // It goes on until its input ends.
        m_process.start(QStringLiteral(CLIP_GNOME_TESTS "/run-shell.sh"),
                        {"bash", "-c", "env -0 > $CLIP_SHELL_HOME/environment; echo \"up $CLIP_SHELL_HOME\"; cat"});
        const bool isUp = eventually([&] { m_said += m_process.readAll(); return m_said.contains("up /") || m_process.state() == QProcess::NotRunning; }, 40'000);
        INFO(m_said.toStdString());
        REQUIRE((isUp && m_process.state() == QProcess::Running));
        const QByteArray home = m_said.sliced(m_said.indexOf("up /") + 3).split('\n').first();
        std::map<QByteArray, QByteArray> values;
        for (const QByteArray& line : bytesOf(QFile::decodeName(home) + "/environment").split('\0'))
            values[line.left(line.indexOf('='))] = line.mid(line.indexOf('=') + 1);
        for (const char* name : {"HOME", "XDG_RUNTIME_DIR", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_STATE_HOME", "XDG_SESSION_TYPE",
                                 "XDG_CURRENT_DESKTOP", "DBUS_SESSION_BUS_ADDRESS", "WAYLAND_DISPLAY", "DISPLAY", "XAUTHORITY", "GSETTINGS_BACKEND"})
            set(name, values.at(name));
        set("XDG_SESSION_ID", {});
        set("CLIP_TEST_REQUESTS", home + "/requests");
        m_home = QFile::decodeName(home);
        static int count = 0;
        m_busName = QStringLiteral("gnome-shell-%1").arg(++count);
        m_bus.emplace(QDBusConnection::connectToBus(QString::fromUtf8(values.at("DBUS_SESSION_BUS_ADDRESS")), m_busName));
        REQUIRE(m_bus->isConnected());
        ask("HideOverview");
    }
    ~GnomeShell()
    {
        m_bus.reset();
        QDBusConnection::disconnectFromBus(m_busName);
        for (const auto& [name, value] : m_before)
            value ? qputenv(name.constData(), *value) : qunsetenv(name.constData());
        m_process.closeWriteChannel();
        CHECK(m_process.waitForFinished(20'000));
        m_said += m_process.readAll();
        INFO(m_said.toStdString());
        CHECK(m_process.exitCode() == 0); // else the Shell has ended or complained about the extension
    }

    QString runtime() const { return m_home + "/runtime"; }
    QString home() const { return m_home; }
    const QDBusConnection& bus() const { return *m_bus; }

    // What clip-recorder has asked the extension for, in this order.
    QByteArrayList requests() const
    {
        const QString path = m_home + "/requests";
        QByteArrayList lines = QFile::exists(path) ? bytesOf(path).split('\n') : QByteArrayList();
        lines.removeAll({});
        return lines;
    }

    // Of the helper in the Shell.
    QVariantList ask(const QString& method, const QVariantList& values = {}) const
    {
        return ask("/org/clip/Test", "org.clip.Test1", method, values);
    }
    QVariantList ask(const QString& path, const QString& interface, const QString& method, const QVariantList& values) const
    {
        QDBusMessage call = QDBusMessage::createMethodCall("org.gnome.Shell", path, interface, method);
        call.setArguments(values);
        const QDBusMessage reply = m_bus->call(call, QDBus::BlockWithGui, 10'000);
        INFO(reply.errorMessage().toStdString());
        REQUIRE(reply.type() == QDBusMessage::ReplyMessage);
        return reply.arguments();
    }
    void activate(const QString& id) const
    {
        REQUIRE(eventually([&] { return ask("Activate", {id}).value(0).toBool(); }, 20'000));
        REQUIRE(eventually([&] { return ask("Active").value(0).toString() == id; }, 20'000));
    }
    // As GNOME does it for the lock screen.
    void switchExtension(bool on) const
    {
        ask("/org/gnome/Shell", "org.gnome.Shell.Extensions", on ? "EnableExtension" : "DisableExtension", {"clip@devlab.by"});
    }

private:
    void set(const char* name, const QByteArray& value)
    {
        m_before.emplace(name, qEnvironmentVariableIsSet(name) ? std::optional(qgetenv(name)) : std::nullopt);
        value.isEmpty() ? qunsetenv(name) : qputenv(name, value);
    }

    QProcess m_process;
    QByteArray m_said;
    QString m_home;
    QString m_busName;
    std::optional<QDBusConnection> m_bus;
    std::map<QByteArray, std::optional<QByteArray>> m_before;
};

// A window of a program on Wayland, with a title that nobody may learn.
class GnomeWindow {
public:
    static constexpr const char* title = "Unique title 7f3a";

    explicit GnomeWindow(const GnomeShell& shell, const QString& id)
    {
        m_process.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        m_process.start("gjs", {"-m", QStringLiteral(CLIP_GNOME_TESTS "/window.js"), id, title});
        shell.activate(id);
    }
    // What has been pressed in it: "a", "Ctrl+v".
    QByteArrayList keys()
    {
        QCoreApplication::processEvents();
        m_said += m_process.readAllStandardOutput();
        QByteArrayList lines = m_said.split('\n');
        lines.removeLast();
        lines.removeAll("shown");
        return lines;
    }
    ~GnomeWindow()
    {
        m_process.kill();
        m_process.waitForFinished();
    }

private:
    QProcess m_process;
    QByteArray m_said;
};

} // namespace clip::test
