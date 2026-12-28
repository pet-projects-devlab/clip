#pragma once

#include <QDBusConnection>
#include <QDBusContext>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusServer>
#include <QObject>
#include <QVariantList>

#include <functional>
#include <memory>
#include <optional>

namespace clip::app {

// A window of another program, as the extension reports it. Its title is never sent.
struct ShellWindow {
    quint64 number = 0; // 0: none
    int pid = 0;
    QString program; // the id of its desktop entry
    QString name;    // of the program, for the user
    QString windowClass;
    bool isSkippedByTaskbar = false;
    bool isX11 = false;
    bool operator==(const ShellWindow&) const = default;
};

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
    QDBusPendingCall call(const QString& method, const QVariantList& values, int timeoutMs, std::function<void(const QDBusMessage&)> answered);

    // Which of these combinations nobody else has, as their words; empty if the extension does not answer. Each word comes
    // back with pressed(). Replaces those of the call before.
    struct Combination {
        QString word;
        QString keys; // as GNOME writes them
    };
    void grab(const QList<Combination>& combinations, std::function<void(std::optional<QStringList>)> answered);

    // Brings a window of this process to the user with the keyboard, also one that is just being opened. The answer tells
    // whether that was done.
    void show(const QString& title, bool isCentred, std::function<void(bool)> answered);

    // The window that is active now; none if the extension does not answer in this time.
    void askActive(int timeoutMs, std::function<void(std::optional<ShellWindow>)> answered);

    // While pressed() is being sent: the window that was active then.
    const std::optional<ShellWindow>& pressedOver() const { return m_pressedOver; }

    // What the extension calls.
    Q_SCRIPTABLE uint Hello(uint number, const QString& version);
    Q_SCRIPTABLE void Pressed(const QString& word, const clip::app::ShellWindow& active);
    Q_SCRIPTABLE void Active(const clip::app::ShellWindow& window) { emit windowActive(window); }
    Q_SCRIPTABLE void Gone(qulonglong number) { emit windowGone(number); }

signals:
    void connected();
    void disconnected();
    void pressed(const QString& word); // a combination
    void windowActive(const clip::app::ShellWindow& window); // number 0: no ordinary one
    void windowGone(quint64 number); // closed or minimised; one that has been active or asked for

private slots:
    void connectionEnded(); // one of them

private:
    void take(const QDBusConnection& connection);
    void drop();

    const QDBusConnection m_bus;
    std::unique_ptr<QDBusServer> m_server;
    QList<QDBusConnection> m_open; // also of those that have not said Hello
    std::optional<QDBusConnection> m_connection; // that has said it last
    std::optional<ShellWindow> m_pressedOver;
};

} // namespace clip::app

Q_DECLARE_METATYPE(clip::app::ShellWindow)
