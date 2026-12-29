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
    for (Subject* subject : {&m_extension, &m_other}) {
        subject->wait.setSingleShot(true);
        subject->wait.setInterval(afterMs);
        connect(&subject->wait, &QTimer::timeout, this, [this, subject] { send(*subject); });
    }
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

void TroubleNotification::setTold(bool withoutIcon)
{
    m_isWithoutIcon = withoutIcon;
    look();
}

void TroubleNotification::look()
{
    const auto reason = m_recording.extensionTrouble();
    const bool isAnother = m_reason != reason;
    m_reason = reason;
    lookAt(m_extension, reason.has_value(), isAnother);
    const bool isUnsupported = m_recording.state() == Recording::State::Unsupported;
    lookAt(m_other, m_isWithoutIcon && !isUnsupported && (m_recording.isRecorderGivenUp() || m_recording.trouble()), false);
}

void TroubleNotification::lookAt(Subject& subject, bool isThere, bool isAnother)
{
    subject.isSeen = isThere && (subject.isSeen || (m_window.isVisible() && !m_window.isMinimized()));
    if (subject.isSeen && !subject.isTold && &subject == &m_extension) {
        subject.isTold = true;
        m_notes.set(subject.note, true);
    }
    if (!isThere || subject.isTold || subject.isSeen || m_recording.isPaused())
        subject.wait.stop();
    else if (isAnother || !subject.wait.isActive())
        subject.wait.start();
}

void TroubleNotification::send(Subject& subject)
{
    subject.isTold = true;
    if (m_notes.has(subject.note))
        return;
    m_notes.set(subject.note, true);
    const QString words = &subject == &m_extension ? extensionText(*m_reason, m_wording) : recordingText(m_recording, m_wording);
    QDBusMessage call = QDBusMessage::createMethodCall(serviceName, servicePath, serviceName, QStringLiteral("Notify"));
    call << QStringLiteral("Clip") << 0U << QStringLiteral("org.clip.Clip") << m_wording(text::notRecording)
         << words.toHtmlEscaped() // GNOME reads it as formatted text
         << QStringList{QStringLiteral("default"), m_wording(text::openClip)}
         << QVariantMap{{QStringLiteral("desktop-entry"), QStringLiteral("org.clip.Clip")}} << -1;
    auto* answer = new QDBusPendingCallWatcher(m_bus.asyncCall(call), this);
    connect(answer, &QDBusPendingCallWatcher::finished, this, [this, &subject, answer] {
        answer->deleteLater();
        const QDBusPendingReply<uint> id = *answer;
        if (!id.isError()) {
            subject.id = id.value();
            return;
        }
        // Nobody has seen it. Another try after the same time.
        m_notes.set(subject.note, false);
        subject.isTold = false;
        look();
    });
}

void TroubleNotification::activationToken(uint id, const QString& token)
{
    for (Subject* subject : {&m_extension, &m_other}) {
        if (id == subject->id)
            subject->token = token;
    }
}

void TroubleNotification::actionInvoked(uint id, const QString& action)
{
    for (Subject* subject : {&m_extension, &m_other}) {
        if (id == subject->id && action == u"default")
            emit openWanted(std::exchange(subject->token, {}));
    }
}

} // namespace clip::app
