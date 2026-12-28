#include "gnome_desktop.hpp"
#include "gnome_shell.hpp"

#include <QDBusConnectionInterface>
#include <QFileInfo>
#include <QLocalSocket>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

const QString clipName = QStringLiteral("org.clip.Clip");

QString windowSocket(const GnomeShell& shell) { return shell.runtime() + "/clip/window.sock"; }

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
