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

// Tells once in a login that GNOME's extension does not work, unless the window has told it already.
class TroubleNotification : public QObject {
    Q_OBJECT
public:
    TroubleNotification(Recording& recording, QWidget& window, const Wording& wording, const QDBusConnection& bus,
                        int afterMs = handover::timeFor("notification", 30'000));

signals:
    // The user has chosen it. The token lets a window come forward.
    void openWanted(const QString& token);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private slots:
    void actionInvoked(uint id, const QString& action);
    void activationToken(uint id, const QString& token);

private:
    void look();
    void send();

    Recording& m_recording;
    QWidget& m_window;
    const Wording m_wording;
    QDBusConnection m_bus;
    const SessionNotes m_notes;
    QTimer m_wait;
    std::optional<GnomeExtension::Reason> m_reason; // that is waited for
    bool m_isTold = false;
    uint m_id = 0;
    QString m_token;
};

} // namespace clip::app
