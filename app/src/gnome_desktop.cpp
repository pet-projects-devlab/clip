#include "gnome_desktop.hpp"

#include "process.hpp"

#include <QDBusArgument>
#include <QDBusConnectionInterface>
#include <QDBusMetaType>
#include <QDBusPendingCallWatcher>

namespace clip::app {

QDBusArgument& operator<<(QDBusArgument& argument, const ShellWindow& window)
{
    argument.beginStructure();
    argument << window.number << window.pid << window.program << window.name << window.windowClass << window.isSkippedByTaskbar << window.isX11;
    argument.endStructure();
    return argument;
}

const QDBusArgument& operator>>(const QDBusArgument& argument, ShellWindow& window)
{
    argument.beginStructure();
    argument >> window.number >> window.pid >> window.program >> window.name >> window.windowClass >> window.isSkippedByTaskbar >> window.isX11;
    argument.endStructure();
    return argument;
}

QDBusArgument& operator<<(QDBusArgument& argument, const GnomeDesktop::Combination& combination)
{
    argument.beginStructure();
    argument << combination.word << combination.keys;
    argument.endStructure();
    return argument;
}

const QDBusArgument& operator>>(const QDBusArgument& argument, GnomeDesktop::Combination& combination)
{
    argument.beginStructure();
    argument >> combination.word >> combination.keys;
    argument.endStructure();
    return argument;
}

namespace {

constexpr int answerMs = 2'000;
constexpr int showMs = 3'000; // the extension waits up to 2 s for the window

const QString socketName = QStringLiteral("window.sock");

} // namespace

GnomeDesktop::GnomeDesktop(const QDBusConnection& bus, QObject* parent) : QObject(parent), m_bus(bus)
{
    qDBusRegisterMetaType<ShellWindow>();
    qDBusRegisterMetaType<Combination>();
    qDBusRegisterMetaType<QList<Combination>>();
}

GnomeDesktop::~GnomeDesktop()
{
    stop();
}

bool GnomeDesktop::listen()
{
    const QDBusConnectionInterface* const names = m_bus.interface();
    if (m_server || !names || names->serviceOwner(QStringLiteral("org.clip.Clip")).value() != m_bus.baseService())
        return false;
    m_server = std::make_unique<QDBusServer>(handover::freePrivateAddress(socketName));
    if (!m_server->isConnected()) {
        m_server.reset();
        return false;
    }
    connect(m_server.get(), &QDBusServer::newConnection, this, &GnomeDesktop::take);
    return true;
}

void GnomeDesktop::stop()
{
    if (!m_server)
        return;
    m_server.reset(); // nobody new
    handover::removePrivateSocket(socketName);
    for (const QDBusConnection& open : std::as_const(m_open))
        QDBusConnection::disconnectFromPeer(open.name());
    m_open.clear();
    drop();
}

void GnomeDesktop::take(const QDBusConnection& connection)
{
    QDBusConnection open = connection;
    open.registerObject(QStringLiteral("/org/clip/Window"), this, QDBusConnection::ExportScriptableInvokables);
    open.connect({}, QStringLiteral("/org/freedesktop/DBus/Local"), QStringLiteral("org.freedesktop.DBus.Local"),
                 QStringLiteral("Disconnected"), this, SLOT(connectionEnded()));
    m_open << open;
}

void GnomeDesktop::connectionEnded()
{
    m_open.removeIf([](const QDBusConnection& open) {
        if (open.isConnected())
            return false;
        QDBusConnection::disconnectFromPeer(open.name());
        return true;
    });
    if (m_connection && !m_connection->isConnected())
        drop();
}

void GnomeDesktop::drop()
{
    if (!m_connection)
        return;
    m_connection.reset();
    emit disconnected();
}

uint GnomeDesktop::Hello(uint number, const QString&)
{
    // The Shell may have been started again before the end of its old connection is noticed.
    if (m_connection && m_connection->name() != connection().name()) {
        const QString old = m_connection->name();
        m_open.removeIf([&](const QDBusConnection& open) { return open.name() == old; });
        QDBusConnection::disconnectFromPeer(old);
    }
    drop();
    if (number == interfaceNumber) {
        m_connection = connection();
        // Queued, so that the answer goes first: the extension grants nothing before.
        QMetaObject::invokeMethod(this, [this] {
            if (m_connection)
                emit connected();
        }, Qt::QueuedConnection);
    }
    return interfaceNumber;
}

void GnomeDesktop::Pressed(const QString& word, const ShellWindow& active)
{
    m_pressedOver = active;
    emit pressed(word);
    m_pressedOver.reset();
}

void GnomeDesktop::grab(const QList<Combination>& combinations, std::function<void(std::optional<QStringList>)> answered)
{
    call(QStringLiteral("Grab"), {QVariant::fromValue(combinations)}, answerMs, [answered = std::move(answered)](const QDBusMessage& reply) {
        answered(reply.type() == QDBusMessage::ReplyMessage ? std::optional(reply.arguments().value(0).toStringList()) : std::nullopt);
    });
}

void GnomeDesktop::show(const QString& title, bool isCentred, std::function<void(bool)> answered)
{
    call(QStringLiteral("Show"), {title, isCentred}, showMs, [answered = std::move(answered)](const QDBusMessage& reply) {
        answered(reply.type() == QDBusMessage::ReplyMessage && reply.arguments().value(0).toBool());
    });
}

void GnomeDesktop::askActive(int timeoutMs, std::function<void(std::optional<ShellWindow>)> answered)
{
    call(QStringLiteral("ActiveWindow"), {}, timeoutMs, [answered = std::move(answered)](const QDBusMessage& reply) {
        const bool isAnswer = reply.type() == QDBusMessage::ReplyMessage && !reply.arguments().isEmpty();
        answered(isAnswer ? std::optional(qdbus_cast<ShellWindow>(reply.arguments().constFirst())) : std::nullopt);
    });
}

QDBusPendingCall GnomeDesktop::call(const QString& method, const QVariantList& values, int timeoutMs, std::function<void(const QDBusMessage&)> answered)
{
    QDBusMessage message = QDBusMessage::createMethodCall({}, QStringLiteral("/org/clip/Desktop"), QStringLiteral("org.clip.Desktop1"), method);
    message.setArguments(values);
    if (!m_connection) {
        QMetaObject::invokeMethod(this, [message, answered = std::move(answered)] {
            answered(message.createErrorReply(QDBusError::Disconnected, QStringLiteral("no extension")));
        }, Qt::QueuedConnection);
        return QDBusPendingCall::fromError(QDBusError(QDBusError::Disconnected, QStringLiteral("no extension")));
    }
    auto* const watcher = new QDBusPendingCallWatcher(m_connection->asyncCall(message, timeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [watcher, answered = std::move(answered)] {
        watcher->deleteLater();
        answered(watcher->reply());
    });
    return *watcher;
}

} // namespace clip::app
