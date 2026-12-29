#include "notification.hpp"

#include "recording_text.hpp"

#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QEvent>
#include <QWidget>

#include <utility>

namespace clip::app {

namespace {

const QString serviceName = QStringLiteral("org.freedesktop.Notifications");
const QString servicePath = QStringLiteral("/org/freedesktop/Notifications");
const QString note = QStringLiteral("gnome-told"); // by a notification or by the window

} // namespace

void CopyNotification::show(const QString& words)
{
    QDBusMessage call = QDBusMessage::createMethodCall(serviceName, servicePath, serviceName, QStringLiteral("Notify"));
    call << QStringLiteral("Clip") << m_id << QStringLiteral("org.clip.Clip") << words << QString() << QStringList()
         << QVariantMap{{QStringLiteral("desktop-entry"), QStringLiteral("org.clip.Clip")},
                        {QStringLiteral("transient"), true},
                        {QStringLiteral("urgency"), QVariant::fromValue(uchar{0})}}
         << 3'000;
    auto* answer = new QDBusPendingCallWatcher(m_bus.asyncCall(call), this);
    connect(answer, &QDBusPendingCallWatcher::finished, this, [this, answer, number = ++m_number] {
        answer->deleteLater();
        const QDBusPendingReply<uint> id = *answer;
        if (id.isError())
            return;
        if (number > m_withdrawnTo)
            m_id = id.value();
        else
            close(id.value());
    });
}

void CopyNotification::withdraw()
{
    m_withdrawnTo = m_number;
    if (m_id != 0)
        close(std::exchange(m_id, 0));
}

void CopyNotification::close(uint id)
{
    QDBusMessage call = QDBusMessage::createMethodCall(serviceName, servicePath, serviceName, QStringLiteral("CloseNotification"));
    call << id;
    m_bus.asyncCall(call);
}

TroubleNotification::TroubleNotification(Recording& recording, QWidget& window, const Wording& wording, const QDBusConnection& bus, int afterMs)
    : m_recording(recording), m_window(window), m_wording(wording), m_bus(bus), m_notes(bus)
{
    m_wait.setSingleShot(true);
    m_wait.setInterval(afterMs);
    connect(&m_wait, &QTimer::timeout, this, &TroubleNotification::send);
    m_bus.connect(serviceName, servicePath, serviceName, QStringLiteral("ActionInvoked"), this, SLOT(actionInvoked(uint, QString)));
    m_bus.connect(serviceName, servicePath, serviceName, QStringLiteral("ActivationToken"), this, SLOT(activationToken(uint, QString)));
    connect(&m_recording, &Recording::changed, this, &TroubleNotification::look);
    m_window.installEventFilter(this);
    look();
}

bool TroubleNotification::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::Show || event->type() == QEvent::WindowStateChange)
        look();
    return QObject::eventFilter(watched, event);
}

void TroubleNotification::look()
{
    const auto& reason = m_recording.extensionTrouble();
    if (reason && !m_isTold && m_window.isVisible() && !m_window.isMinimized()) {
        m_isTold = true;
        m_notes.set(note, true);
    }
    if (!reason || m_isTold || m_recording.isPaused()) {
        m_wait.stop();
        m_reason.reset();
    } else if (m_reason != reason) {
        m_reason = reason;
        m_wait.start();
    }
}

void TroubleNotification::send()
{
    m_isTold = true;
    if (m_notes.has(note))
        return;
    m_notes.set(note, true);
    QDBusMessage call = QDBusMessage::createMethodCall(serviceName, servicePath, serviceName, QStringLiteral("Notify"));
    call << QStringLiteral("Clip") << 0U << QStringLiteral("org.clip.Clip") << m_wording(text::notRecording)
         << extensionText(*m_reason, m_wording).toHtmlEscaped() // GNOME reads it as formatted text
         << QStringList{QStringLiteral("default"), m_wording(text::openClip)}
         << QVariantMap{{QStringLiteral("desktop-entry"), QStringLiteral("org.clip.Clip")}} << -1;
    auto* answer = new QDBusPendingCallWatcher(m_bus.asyncCall(call), this);
    connect(answer, &QDBusPendingCallWatcher::finished, this, [this, answer] {
        answer->deleteLater();
        const QDBusPendingReply<uint> id = *answer;
        if (!id.isError()) {
            m_id = id.value();
            return;
        }
        // Nobody has seen it. Another try after the same time.
        m_notes.set(note, false);
        m_isTold = false;
        m_reason.reset();
        look();
    });
}

void TroubleNotification::activationToken(uint id, const QString& token)
{
    if (id == m_id)
        m_token = token;
}

void TroubleNotification::actionInvoked(uint id, const QString& action)
{
    if (id == m_id && action == u"default")
        emit openWanted(std::exchange(m_token, {}));
}

} // namespace clip::app
