#pragma once

#include "process.hpp"
#include "recording.hpp"
#include "wording.hpp"

#include <QPointer>

namespace clip::app {

// Tells what has become of a choice when the small window has gone. Each one takes the place of the one before, and
// nobody waits for the desktop to show it.
class CopyNotification : public QObject {
    Q_OBJECT
public:
    explicit CopyNotification(const QDBusConnection& bus = QDBusConnection::sessionBus()) : m_bus(bus) {}
    void show(const QString& words);
    void withdraw(); // the last one, if it is still there

private:
    void close(uint id);

    QDBusConnection m_bus;
    uint m_id = 0;             // of the last one
    quint64 m_number = 0;      // of the last one that has been sent
    quint64 m_withdrawnTo = 0; // up to this one they are not wanted any more
};

// Tells once in a login that GNOME's extension does not work, unless the window has told it already. Without an icon in the
// tray, once more for any other reason why nothing is recorded; what the window has shown of that counts only until it is over.
class TroubleNotification : public QObject {
    Q_OBJECT
public:
    TroubleNotification(Recording& recording, QWidget& window, const Wording& wording, const QDBusConnection& bus,
                        int afterMs = handover::timeFor("notification", 30'000));

    void setTold(bool withoutIcon); // whether that other trouble is told; not before it is said

signals:
    // The user has chosen it. The token lets a window come forward.
    void openWanted(const QString& token);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private slots:
    void actionInvoked(uint id, const QString& action);
    void activationToken(uint id, const QString& token);

private:
    struct Subject {
        explicit Subject(const QString& name) : note(name) {}
        const QString note; // told in this login
        QTimer wait;
        bool isTold = false;
        bool isSeen = false; // in the window, since it began
        uint id = 0;
        QString token;
    };
    void look();
    void lookAt(Subject& subject, bool isThere, bool isAnother);
    void send(Subject& subject);

    Recording& m_recording;
    QWidget& m_window;
    const Wording m_wording;
    QDBusConnection m_bus;
    const SessionNotes m_notes;
    Subject m_extension{QStringLiteral("gnome-told")};
    Subject m_other{QStringLiteral("trouble-told")};
    std::optional<GnomeExtension::Reason> m_reason; // that is waited for
    bool m_isWithoutIcon = false;
};

} // namespace clip::app
