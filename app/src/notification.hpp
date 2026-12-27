#pragma once

#include "process.hpp"
#include "recording.hpp"
#include "wording.hpp"

#include <QPointer>

namespace clip::app {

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
