#pragma once

#include "offer.hpp"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDir>
#include <QSize>
#include <QTemporaryDir>

#include <algorithm>
#include <map>
#include <optional>

#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace clip::test {

// KWin without a screen, with a socket for Wayland programs and an X11 display for the others.
class KWin {
public:
    struct Options {
        bool hasShortcuts = false; // then it also has the service org.kde.kglobalaccel, as in Plasma
        int screens = 1;
        QSize size = {1024, 768}; // of each screen
        QByteArray layouts = "us"; // the first one is active
        bool isStrict = false; // then it refuses its own protocols to programs without a desktop file, as in Plasma
    };

    KWin() : KWin(Options()) {}
    explicit KWin(const Options& options) : m_options(options)
    {
        QDir().mkdir("/tmp/.X11-unix");
        // Debian's program has a capability that a container may not grant; a copy is without it.
        REQUIRE(QFile::copy("/usr/bin/kwin_wayland", m_folder.filePath("kwin_wayland")));
        QFile report(m_folder.filePath("report")); // KWin starts it with the variables of its session
        REQUIRE(report.open(QIODevice::WriteOnly));
        report.write(("#!/bin/sh\necho \"$DISPLAY $XAUTHORITY\" > " + m_folder.path() + "/part\nmv " + m_folder.path() + "/part "
                      + m_folder.path() + "/display\n").toUtf8());
        report.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        report.close();

        for (const char* name : changed)
            m_before[name] = qEnvironmentVariableIsSet(name) ? std::optional(qgetenv(name)) : std::nullopt;
        // This process has the socket, as Plasma's wrapper has it, so that it stays when KWin goes.
        sockaddr_un address{.sun_family = AF_UNIX, .sun_path = {}};
        const QByteArray path = QFile::encodeName(m_folder.filePath("clip-kwin"));
        REQUIRE(path.size() < qsizetype(sizeof address.sun_path));
        std::ranges::copy(path, address.sun_path);
        REQUIRE(::bind(m_socket, reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0);
        REQUIRE(::listen(m_socket, 128) == 0);
        start();
        useWayland();
    }
    ~KWin()
    {
        ::close(m_socket);
        for (const auto& [name, value] : m_before)
            value ? qputenv(name, *value) : qunsetenv(name);
        m_process.terminate();
        if (!m_process.waitForFinished(5'000))
            m_process.kill();
        m_process.waitForFinished();
    }

    // As after a crash: another one takes its place, and programs may connect to it again.
    void replace()
    {
        m_process.kill();
        m_process.waitForFinished();
        QFile::remove(m_folder.filePath("display"));
        start();
        useWayland();
    }

    // What the programs started from now on are.
    void useWayland() const
    {
        qputenv("WAYLAND_DISPLAY", QFile::encodeName(m_folder.filePath("clip-kwin")));
        useX11(); // as in a real session, where Wayland programs can reach both
        qputenv("QT_QPA_PLATFORM", "wayland");
    }
    void useX11() const
    {
        qputenv("QT_QPA_PLATFORM", "xcb");
        qputenv("DISPLAY", m_x11Display);
        qputenv("XAUTHORITY", m_x11Authority);
    }

    // Runs this script in KWin. It stays loaded under this name, and no number is used twice as long as nothing is unloaded.
    void run(const QByteArray& script, const QString& name)
    {
        const QString path = load(script, name);
        call(path, "org.kde.kwin.Script.run");
        call("/Scripting", "org.kde.kwin.Scripting.start"); // in case the number belongs to another script
    }
    // The same without waiting for it.
    void begin(const QByteArray& script, const QString& name)
    {
        QDBusConnection::sessionBus().asyncCall(QDBusMessage::createMethodCall("org.kde.KWin", load(script, name), "org.kde.kwin.Script", "run"));
    }
    bool isLoaded(const QString& name) const
    {
        const QDBusReply<bool> answer = call("/Scripting", "org.kde.kwin.Scripting.isScriptLoaded", {name});
        REQUIRE(answer.isValid());
        return answer.value();
    }
    // Makes the window of this program active, for so long.
    void activate(const QByteArray& id, int ms = 1'000)
    {
        run("for (const w of workspace.windowList()) if (w.desktopFileName == '" + id + "' || w.resourceClass == '" + id
                + "') workspace.activeWindow = w;", QStringLiteral("activate-%1").arg(++m_scripts));
        QTest::qWait(ms);
    }

private:
    QString load(const QByteArray& script, const QString& name)
    {
        QFile file(m_folder.filePath(name + ".js"));
        REQUIRE(file.open(QIODevice::WriteOnly));
        file.write(script);
        file.close();
        const QDBusReply<int> number = call("/Scripting", "org.kde.kwin.Scripting.loadScript", {file.fileName(), name});
        REQUIRE(number.isValid());
        REQUIRE(number.value() >= 0);
        return "/Scripting/Script" + QString::number(number.value());
    }
    void start()
    {
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert("KWIN_COMPOSE", "Q");
        environment.insert("QT_QPA_PLATFORM", "offscreen");
        environment.insert("XDG_RUNTIME_DIR", m_folder.path());
        environment.insert("XDG_CONFIG_HOME", m_folder.path()); // for its hotkeys, too
        QFile keyboard(m_folder.filePath("kxkbrc"));
        REQUIRE(keyboard.open(QIODevice::WriteOnly));
        keyboard.write("[Layout]\nUse=true\nLayoutList=" + m_options.layouts + '\n');
        keyboard.close();
        if (m_options.isStrict)
            environment.remove("KWIN_WAYLAND_NO_PERMISSION_CHECKS");
        else
            environment.insert("KWIN_WAYLAND_NO_PERMISSION_CHECKS", "1"); // no desktop file names the programs of the tests
        environment.remove("DISPLAY");
        m_process.setProcessEnvironment(environment);
        m_process.setProcessChannelMode(QProcess::MergedChannels);
        m_process.setChildProcessModifier([this] { ::fcntl(m_socket, F_SETFD, 0); });
        QStringList arguments{"--wayland-fd", QString::number(m_socket), "--virtual", "--no-lockscreen", "--socket", "clip-kwin",
                              "--output-count", QString::number(m_options.screens), "--width", QString::number(m_options.size.width()),
                              "--height", QString::number(m_options.size.height()), "--xwayland", m_folder.filePath("report")};
        if (!m_options.hasShortcuts)
            arguments << "--no-global-shortcuts";
        m_process.start(m_folder.filePath("kwin_wayland"), arguments);
        const bool isReady = eventually([&] { return QFile::exists(m_folder.filePath("display")); }, 20'000);
        INFO(m_process.readAll().toStdString());
        REQUIRE(isReady);
        QFile display(m_folder.filePath("display"));
        REQUIRE(display.open(QIODevice::ReadOnly));
        const QByteArrayList parts = display.readAll().trimmed().split(' ');
        m_x11Display = parts.first();
        m_x11Authority = parts.value(1);
        REQUIRE_FALSE(m_x11Display.isEmpty());
    }
    static QDBusMessage call(const QString& path, const QString& method, const QVariantList& values = {})
    {
        QDBusMessage message = QDBusMessage::createMethodCall("org.kde.KWin", path, method.section('.', 0, -2), method.section('.', -1));
        message.setArguments(values);
        return QDBusConnection::sessionBus().call(message);
    }

    const Options m_options;
    int m_scripts = 0;
    const int m_socket = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    static constexpr const char* changed[] = {"WAYLAND_DISPLAY", "QT_QPA_PLATFORM", "DISPLAY", "XAUTHORITY"};
    QTemporaryDir m_folder;
    QProcess m_process;
    QByteArray m_x11Display;
    QByteArray m_x11Authority;
    std::map<const char*, std::optional<QByteArray>> m_before;
};

} // namespace clip::test
