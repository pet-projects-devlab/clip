#include "tray.hpp"
#include "icons.hpp"
#include "recording_text.hpp"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>

namespace clip::app {

namespace {

const QString watcherName = QStringLiteral("org.kde.StatusNotifierWatcher"); // on every desktop
const QString watcherPath = QStringLiteral("/StatusNotifierWatcher");

struct TrayState {
    TrayLook look;
    QString words;
};

TrayState stateOf(const Recording& recording, const Wording& wording)
{
    const QString words = recordingText(recording, wording);
    if (recording.state() == Recording::State::Paused)
        return {TrayLook::Paused, words};
    if (recording.state() == Recording::State::NotWorking || recording.state() == Recording::State::Unsupported)
        return {TrayLook::Trouble, words};
    const Recording::Report& report = recording.report();
    if (const int all = report.tooLarge + report.noAnswer + report.lost + report.notSaved + report.tooEarly; all > 0)
        return {TrayLook::Trouble, wording(text::trayNotRecorded, wording.number(all))};
    if (report.loop)
        return {TrayLook::Trouble, wording(text::copiedTooOften)};
    return {TrayLook::Recording, words};
}

} // namespace

QIcon trayIcon(TrayLook look)
{
    const QIcon drawing = look == TrayLook::Recording ? programIcon() : trayDrawing(look == TrayLook::Paused ? "tray-paused" : "tray-trouble");
    QIcon icon; // as pictures: the panel would look a name up in its own theme
    for (const int size : {16, 22, 24, 32, 44, 48, 64})
        icon.addPixmap(drawing.pixmap(QSize(size, size), 1.0));
    return icon;
}

Tray::Tray(Recording& recording, const Wording& wording, bool isWanted, QObject* parent)
    : QObject(parent), m_recording(recording), m_wording(wording), m_isWanted(isWanted)
{
    m_state = m_menu.addAction(QString());
    m_state->setObjectName(QStringLiteral("state"));
    m_state->setEnabled(false);
    m_package = new QAction(&m_menu);
    m_package->setObjectName(QStringLiteral("package"));
    m_package->setEnabled(false);
    m_open = m_menu.addAction(QString());
    m_open->setObjectName(QStringLiteral("open"));
    connect(m_open, &QAction::triggered, this, &Tray::openWanted);
    m_pause = m_menu.addAction(QString());
    m_pause->setObjectName(QStringLiteral("pause"));
    connect(m_pause, &QAction::triggered, this, [this] { m_recording.setPaused(!m_recording.isPaused()); });
    m_menu.addSeparator();
    QAction* settings = m_menu.addAction(QString());
    settings->setObjectName(QStringLiteral("settings"));
    connect(settings, &QAction::triggered, this, &Tray::settingsWanted);
    QAction* quit = m_menu.addAction(QString());
    quit->setObjectName(QStringLiteral("quit"));
    // Later, because it takes away the icon whose message is being handled.
    connect(quit, &QAction::triggered, this, &Tray::quitWanted, Qt::QueuedConnection);
    connect(&m_recording, &Recording::changed, this, &Tray::showState);
    m_wording.keep(this, [=, this] {
        m_package->setText(m_wording(text::newPackageNeeded));
        m_open->setText(m_wording(text::openClip));
        settings->setText(m_wording(text::settingsMore));
        quit->setText(m_wording(text::quit));
        showState();
    });

    QDBusConnection bus = QDBusConnection::sessionBus();
    auto* service = new QDBusServiceWatcher(watcherName, bus, QDBusServiceWatcher::WatchForRegistration, this);
    connect(service, &QDBusServiceWatcher::serviceRegistered, this, &Tray::lookForHost);
    bus.connect(watcherName, watcherPath, watcherName, QStringLiteral("StatusNotifierHostRegistered"), this, SLOT(lookForHost()));
    lookForHost();
}

void Tray::lookForHost()
{
    if (m_icon || m_isOver || !m_isWanted)
        return;
    QDBusMessage question = QDBusMessage::createMethodCall(watcherName, watcherPath, QStringLiteral("org.freedesktop.DBus.Properties"),
                                                           QStringLiteral("Get"));
    question << watcherName << QStringLiteral("IsStatusNotifierHostRegistered");
    question.setAutoStartService(false);
    auto* answer = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(question), this);
    connect(answer, &QDBusPendingCallWatcher::finished, this, [this, answer] {
        const QDBusPendingReply<QVariant> reply = *answer;
        answer->deleteLater();
        if (!m_icon && !m_isOver && m_isWanted && !reply.isError() && reply.value().toBool())
            create();
    });
}

void Tray::create()
{
    m_icon = std::make_unique<QSystemTrayIcon>();
    m_icon->setContextMenu(&m_menu);
    connect(m_icon.get(), &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason != QSystemTrayIcon::Context)
            emit openWanted();
    });
    showState();
    m_icon->show();
}

void Tray::setWanted(bool isWanted)
{
    if (m_isWanted == isWanted)
        return;
    m_isWanted = isWanted;
    m_icon.reset();
    m_look.reset(); // the next one has no picture yet
    lookForHost();
}

void Tray::hide()
{
    m_isOver = true;
    if (m_icon)
        m_icon->hide();
}

void Tray::showState()
{
    const TrayState state = stateOf(m_recording, m_wording);
    m_state->setText(QString(state.words).replace(u'&', QStringLiteral("&&")));
    if (!m_recording.doesNotFitQt())
        m_menu.removeAction(m_package);
    else if (!m_menu.actions().contains(m_package))
        m_menu.insertAction(m_open, m_package);
    m_pause->setText(m_wording(m_recording.isPaused() ? text::resumeRecording : text::pauseRecording));
    m_pause->setEnabled(m_recording.state() != Recording::State::Unsupported);
    if (!m_icon)
        return;
    QString toolTip = QStringLiteral("Clip · ") + state.words;
    if (m_recording.doesNotFitQt())
        toolTip += u'\n' + m_wording(text::newPackageNeeded);
    if (m_icon->toolTip() != toolTip)
        m_icon->setToolTip(toolTip);
    if (m_look != state.look) {
        m_look = state.look;
        m_icon->setIcon(trayIcon(state.look));
    }
}

} // namespace clip::app
