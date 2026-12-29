#include "gnome_extension.hpp"

#include <QDBusArgument>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>

#include <algorithm>
#include <utility>

namespace clip::app {

namespace {

const QString uuid = QStringLiteral("clip@devlab.by");
const QString shellName = QStringLiteral("org.gnome.Shell");
const QString shellPath = QStringLiteral("/org/gnome/Shell");
const QString shellInterface = QStringLiteral("org.gnome.Shell.Extensions");
const QString propertiesInterface = QStringLiteral("org.freedesktop.DBus.Properties");
constexpr int answerMs = 5'000;

// Of GNOME Shell, in extensionUtils.js.
enum ShellState { Active = 1, Inactive = 2, Error = 3, OutOfDate = 4, Initialised = 6, Deactivating = 7, Activating = 8 };

QDBusMessage questionTo(const QString& interface, const QString& method, const QVariantList& values)
{
    QDBusMessage question = QDBusMessage::createMethodCall(shellName, shellPath, interface, method);
    question.setArguments(values);
    question.setAutoStartService(false);
    return question;
}

QString folderIn(const QString& dataFolder)
{
    return QDir::cleanPath(dataFolder + QStringLiteral("/gnome-shell/extensions/") + uuid);
}

QString metadataIn(const QString& folder)
{
    return folder + QStringLiteral("/metadata.json");
}

QString ownFolder()
{
    return folderIn(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation));
}

// The system's folder of the extension; empty if there is none. The user's data folder can be one of the system's through a link:
// that one counts only if there is no other.
QString installedFolder()
{
    const QString own = ownFolder();
    const QString realOwn = QFileInfo(own).canonicalFilePath();
    QString linked;
    for (const QString& dataFolder : QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation)) {
        const QString folder = folderIn(dataFolder);
        if (folder == own || !QFile::exists(metadataIn(folder)))
            continue;
        if (QFileInfo(folder).canonicalFilePath() != realOwn)
            return folder;
        linked = folder;
    }
    return linked;
}

// Whether the installed extension supports this version, compared as GNOME Shell does it.
bool isNamedByInstalled(const QString& majorVersion)
{
    const QString folder = installedFolder();
    QFile file(metadataIn(folder));
    if (majorVersion.isEmpty() || folder.isEmpty() || !file.open(QIODevice::ReadOnly))
        return false;
    const QJsonArray versions = QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("shell-version")).toArray();
    return std::ranges::any_of(versions, [&](const QJsonValue& version) { return version.toString().startsWith(majorVersion); });
}

} // namespace

GnomeExtension::GnomeExtension(const Times& times, const QDBusConnection& bus, QObject* parent) : QObject(parent), m_bus(bus)
{
    m_poll.setInterval(times.askMs);
    connect(&m_poll, &QTimer::timeout, this, &GnomeExtension::ask);
    m_silence.setSingleShot(true);
    m_silence.setInterval(times.silenceMs);
    connect(&m_silence, &QTimer::timeout, this, [this] { setCandidate(Reason{Trouble::Error}); });
    m_hold.setSingleShot(true);
    m_hold.setInterval(times.holdMs);
    connect(&m_hold, &QTimer::timeout, this, [this] {
        m_reason = shownReason();
        emit changed();
    });
    m_bus.connect(shellName, shellPath, shellInterface, QStringLiteral("ExtensionStateChanged"), this, SLOT(ask()));
    m_bus.connect(shellName, shellPath, propertiesInterface, QStringLiteral("PropertiesChanged"), this, SLOT(ask()));
}

void GnomeExtension::setCode(const QString& code)
{
    if (std::exchange(m_code, code) == code)
        return;
    m_poll.stop();
    m_silence.stop();
    m_hold.stop();
    m_candidate.reset();
    m_reason.reset();
    if (code == u"waiting-for-extension") {
        m_silence.start();
        m_poll.start();
        ask();
    } else if (isMissed()) {
        setCandidate(Reason{code == u"extension-version" ? Trouble::Updated : Trouble::Error});
    }
    emit changed();
}

QString GnomeExtension::ownCopy()
{
    const QString own = ownFolder();
    const QString installed = installedFolder();
    if (installed.isEmpty() || !QFile::exists(metadataIn(own))
        || QFileInfo(own).canonicalFilePath() == QFileInfo(installed).canonicalFilePath())
        return {};
    const QString home = QDir::homePath() + u'/';
    return own.startsWith(home) ? QStringLiteral("~/") + own.sliced(home.size()) : own;
}

void GnomeExtension::turnOn()
{
    m_bus.asyncCall(questionTo(shellInterface, QStringLiteral("EnableExtension"), {uuid}), answerMs);
}

void GnomeExtension::askShell(const QDBusMessage& question, const std::function<void(const QVariantMap&)>& answered)
{
    auto* answer = new QDBusPendingCallWatcher(m_bus.asyncCall(question, answerMs), this);
    connect(answer, &QDBusPendingCallWatcher::finished, this, [this, answer, answered] {
        answer->deleteLater();
        const QDBusPendingReply<QVariantMap> reply = *answer;
        if (!reply.isError()) {
            answered(reply.value());
            return;
        }
        m_isAsking = false;
        judge({});
    });
}

void GnomeExtension::ask()
{
    if (!m_poll.isActive())
        return; // nobody wants to know
    if (std::exchange(m_isAsking, true)) {
        m_asksAgain = true; // the answer on its way may be older than the news
        return;
    }
    m_asksAgain = false;
    askShell(questionTo(propertiesInterface, QStringLiteral("GetAll"), {shellInterface}), [this](const QVariantMap& properties) {
        m_properties = properties;
        askShell(questionTo(shellInterface, QStringLiteral("GetExtensionInfo"), {uuid}), [this](const QVariantMap& info) {
            m_isAsking = false;
            judge(info);
            if (m_asksAgain)
                ask();
        });
    });
}

void GnomeExtension::judge(const std::optional<QVariantMap>& info)
{
    if (!m_poll.isActive())
        return;
    const Judgement judgement = info ? judgementOf(*info) : Judgement{};
    if (judgement.isExplained) {
        m_silence.stop();
        setCandidate(judgement.reason);
    } else if (m_candidate != Reason{Trouble::Error}) {
        setCandidate({});
        if (!m_silence.isActive())
            m_silence.start();
    }
}

GnomeExtension::Judgement GnomeExtension::judgementOf(const QVariantMap& info) const
{
    if (info.isEmpty()) {
        const bool isInstalled = !QStandardPaths::locate(QStandardPaths::GenericDataLocation,
                                                         QStringLiteral("gnome-shell/extensions/%1/metadata.json").arg(uuid)).isEmpty();
        return {true, Reason{isInstalled ? Trouble::New : Trouble::Missing}};
    }
    const int state = info.value(QStringLiteral("state")).toInt(); // it comes as a double
    const QVariant isEnabled = info.value(QStringLiteral("enabled"));
    const QVariant areAllOn = m_properties.value(QStringLiteral("UserExtensionsEnabled"));
    if (state == OutOfDate) {
        const QString version = m_properties.value(QStringLiteral("ShellVersion")).toString().section(u'.', 0, 0);
        return {true, isNamedByInstalled(version) ? Reason{Trouble::Updated} : Reason{Trouble::Version, version}};
    }
    if (areAllOn.typeId() == QMetaType::Bool && !areAllOn.toBool())
        return {true, Reason{Trouble::AllOff}};
    if (state == Error)
        return {true, Reason{Trouble::Error, info.value(QStringLiteral("error")).toString().simplified().left(200)}};
    if (isEnabled.typeId() != QMetaType::Bool)
        return {};
    if (!isEnabled.toBool())
        return {true, Reason{Trouble::Off}};
    return {state == Inactive || state == Initialised || state == Deactivating || state == Activating, {}};
}

// An own copy is named only here: judge() compares the candidate with what it has found itself.
std::optional<GnomeExtension::Reason> GnomeExtension::shownReason() const
{
    const bool canComeFromCopy = m_candidate && (m_candidate->trouble == Trouble::Updated || m_candidate->trouble == Trouble::Error)
        && m_code != u"no-connection"; // that is the recorder's trouble
    const QString folder = canComeFromCopy ? ownCopy() : QString();
    return folder.isEmpty() ? m_candidate : Reason{Trouble::OwnCopy, folder};
}

void GnomeExtension::setCandidate(const std::optional<Reason>& reason)
{
    if (reason == m_candidate)
        return;
    m_candidate = reason;
    m_hold.stop();
    if (reason)
        m_hold.start();
    if (m_reason) {
        m_reason.reset();
        emit changed();
    }
}

} // namespace clip::app
