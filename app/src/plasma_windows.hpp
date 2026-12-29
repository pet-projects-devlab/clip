#pragma once

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QTimer>

#include <functional>
#include <memory>
#include <optional>

namespace clip::app {

// What KWin lets Clip know and do on KDE Wayland: which windows there are, which one is active, which modifier keys are
// down, and pressing keys. Titles are never read.
class PlasmaWindows : public QObject {
    Q_OBJECT
public:
    struct Window {
        QByteArray id;
        QString appId; // of a program without a desktop entry its class
        qint64 pid = 0;
        bool isActive = false;
        bool isMinimised = false;
        bool isSkippedByTaskbar = false;
    };
    enum class Modifier { Alt = 3, Ctrl, Shift, Meta, AltGr }; // the numbers of the protocol
    enum class Access { Pending, Ready, Refused, None };

    explicit PlasmaWindows(QString appId = QStringLiteral("org.clip.Clip"), QObject* parent = nullptr);
    ~PlasmaWindows() override;

    // Whether windows, keys and pressing are all there.
    Access access() const;
    std::optional<Window> active() const;
    std::optional<Window> find(const QByteArray& id) const;
    void activate(const QByteArray& id);
    // The newest window of this program, also if it appears only within the next second. Plasma gives a hotkey no right
    // to bring it forward in the ordinary way.
    void activateOwn();

    // The answers come after everything that KWin had to say before. They do not come if KWin goes.
    void askModifiers(std::function<void(const QSet<Modifier>& down)> answer);
    void setKey(quint32 code, bool isDown); // a number of evdev

signals:
    void changed();

private:
    struct Connection; // to one KWin

    Connection* current() const;
    void connectAnew();
    void lookForOwn();

    const QString m_appId;
    Connection* m_connection = nullptr;
    QTimer m_ownLimit;
    QByteArray m_ownAsked; // the window that has been asked to come forward
};

inline size_t qHash(PlasmaWindows::Modifier key, size_t seed = 0) { return ::qHash(static_cast<int>(key), seed); }

} // namespace clip::app
