#pragma once

#include <QDBusConnection>
#include <QDBusContext>
#include <QDBusMessage>
#include <QDBusServer>
#include <QObject>
#include <QVariantList>

#include <functional>
#include <memory>
#include <optional>

namespace clip::app {

// Clip's end of the connection to its extension inside GNOME Shell, which holds the hotkeys, brings windows forward and
// pastes. The two talk over a private socket; on the session bus there is only the name of Clip.
class GnomeDesktop : public QObject, protected QDBusContext {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.clip.Window1")
public:
    // Changes only if working together would break between an older and a newer side. New methods do not change it.
    static constexpr uint interfaceNumber = 1;

    explicit GnomeDesktop(const QDBusConnection& bus = QDBusConnection::sessionBus(), QObject* parent = nullptr);
    ~GnomeDesktop() override;

    // To be called as soon as this process has the name org.clip.Clip. False without the name, because the socket would
    // take the place of that of another Clip, or if the socket cannot be made.
    bool listen();
    // Before the name is given back.
    void stop();

    // Whether there is an extension with the same interface.
    bool isConnected() const { return m_connection.has_value(); }

    // A method of the extension. `answered` comes later, in this thread: with the answer, or with an error if there is
    // none within this time.
    void call(const QString& method, const QVariantList& values, int timeoutMs, std::function<void(const QDBusMessage&)> answered);

    // What the extension calls.
    Q_SCRIPTABLE uint Hello(uint number, const QString& version);

signals:
    void connected();
    void disconnected();

private slots:
    void connectionEnded(); // one of them

private:
    void take(const QDBusConnection& connection);
    void drop();

    const QDBusConnection m_bus;
    std::unique_ptr<QDBusServer> m_server;
    QList<QDBusConnection> m_open; // also of those that have not said Hello
    std::optional<QDBusConnection> m_connection; // that has said it last
};

} // namespace clip::app
