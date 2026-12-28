#include "extension_source.hpp"
#include "process.hpp"

#include <QDBusConnectionInterface>
#include <QDBusError>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusUnixFileDescriptor>
#include <QElapsedTimer>
#include <QFile>
#include <QStandardPaths>

#include <algorithm>
#include <cerrno>

#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

namespace clip::recorder {

using namespace handover;

namespace {

constexpr int stepMs = 20;
constexpr int pipeSize = 1024 * 1024;
constexpr qsizetype chunkSize = 256 * 1024;

const QString extensionPath = QStringLiteral("/org/clip/Extension");
const QString extensionInterface = QStringLiteral("org.clip.Extension1");

QString folder()
{
    return QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + QStringLiteral("/clip");
}

// Makes the folder private and removes what a killed recorder has left.
QString freeAddress()
{
    const QString socket = folder() + QStringLiteral("/extension.sock");
    QFile::setPermissions(folder(), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    QFile::remove(socket);
    // In addresses of D-Bus only these may stand for themselves.
    return QStringLiteral("unix:path=") + QString::fromLatin1(QFile::encodeName(socket).toPercentEncoding("/\\*", "~"));
}

QDBusMessage extensionCall(const QString& method, const QVariantList& values)
{
    QDBusMessage message = QDBusMessage::createMethodCall({}, extensionPath, extensionInterface, method);
    message.setArguments(values);
    return message;
}

struct FileDescriptor {
    int number = -1;
    FileDescriptor() = default;
    FileDescriptor(const FileDescriptor&) = delete;
    FileDescriptor& operator=(const FileDescriptor&) = delete;
    ~FileDescriptor() { close(); }
    void close()
    {
        if (number >= 0)
            ::close(std::exchange(number, -1));
    }
};

} // namespace

ExtensionSource::ExtensionSource(const Times& times, const QDBusConnection& bus)
    : m_times(times), m_bus(bus), m_server(freeAddress()), m_state{RecorderState::NotWorking, QStringLiteral("waiting-for-extension")}
{
    connect(&m_server, &QDBusServer::newConnection, this, &ExtensionSource::take);
    QDBusConnectionInterface* const names = m_bus.interface();
    if (!m_server.isConnected() || !names) {
        m_state.reason = QStringLiteral("no-connection");
        return;
    }
    // Queued, because a recorder that has just been killed may still have the name for a moment.
    names->registerService(QStringLiteral("org.clip.Recorder"), QDBusConnectionInterface::QueueService);
}

ExtensionSource::~ExtensionSource()
{
    if (QDBusConnectionInterface* const names = m_bus.interface())
        names->unregisterService(QStringLiteral("org.clip.Recorder"));
    for (const QDBusConnection& open : std::as_const(m_open))
        QDBusConnection::disconnectFromPeer(open.name());
    QFile::remove(folder() + QStringLiteral("/extension.sock"));
}

bool ExtensionSource::isSupported()
{
    return qgetenv("XDG_CURRENT_DESKTOP").split(':').contains("GNOME");
}

void ExtensionSource::take(const QDBusConnection& connection)
{
    QDBusConnection open = connection;
    open.registerObject(QStringLiteral("/org/clip/Recorder"), this, QDBusConnection::ExportScriptableInvokables);
    open.connect({}, QStringLiteral("/org/freedesktop/DBus/Local"), QStringLiteral("org.freedesktop.DBus.Local"),
                 QStringLiteral("Disconnected"), this, SLOT(connectionEnded()));
    m_open << open;
}

void ExtensionSource::connectionEnded()
{
    m_open.removeIf([](const QDBusConnection& open) {
        if (open.isConnected())
            return false;
        QDBusConnection::disconnectFromPeer(open.name());
        return true;
    });
    if (!m_connection || m_connection->isConnected())
        return;
    m_connection.reset();
    m_names.clear();
    setState(RecorderState::NotWorking, QStringLiteral("waiting-for-extension"));
}

void ExtensionSource::setState(RecorderState state, const QString& reason)
{
    const State now{state, reason};
    if (m_state == now)
        return;
    m_state = now;
    emit stateChanged(m_state);
}

uint ExtensionSource::Hello(uint number, const QString&)
{
    // The Shell may have been started again before the end of its old connection is noticed.
    if (m_connection && m_connection->name() != connection().name()) {
        const QString old = m_connection->name();
        setState(RecorderState::NotWorking, QStringLiteral("waiting-for-extension"));
        m_open.removeIf([&](const QDBusConnection& open) { return open.name() == old; });
        QDBusConnection::disconnectFromPeer(old);
    }
    m_connection = connection();
    if (number == interfaceNumber)
        setState(RecorderState::Recording, {});
    else
        setState(RecorderState::NotWorking, QStringLiteral("extension-version"));
    return interfaceNumber;
}

void ExtensionSource::Changed(uint changes, bool present, bool refill, const QStringList& formats, const QString& programId,
                              const QString& programName, const QStringList& recentIds)
{
    if (m_state.state != RecorderState::Recording || connection().name() != m_connection->name())
        return;
    if (timeFor("windows", 0) != 0) // for checks in real sessions
        std::fprintf(stderr, "clip-recorder: window: %s, before it: %s\n", qUtf8Printable(programId), qUtf8Printable(recentIds.join(u' ')));
    m_names.clear();
    for (const QString& name : formats)
        m_names << name.toUtf8();
    if (m_names.isEmpty()) {
        m_undelivered.reset();
        return;
    }
    Change change;
    change.changes = static_cast<int>(std::clamp(changes, 1u, 1'000'000u)) + (m_undelivered ? m_undelivered->changes : 0);
    change.present = present;
    change.refill = refill;
    if (present && refill)
        change.changes = 2; // the original is unknown, as after a missed change
    change.program = programOf(programId, programName);
    change.possible = recentIds;
    m_undelivered = change;
    // The extension gets its answer first, because it allows no reading before.
    QMetaObject::invokeMethod(this, &ExtensionSource::deliver, Qt::QueuedConnection);
}

void ExtensionSource::deliver()
{
    if (const std::optional<Change> change = std::exchange(m_undelivered, {}))
        reportChange(*change);
}

std::optional<Program> ExtensionSource::programOf(const QString& id, const QString& name)
{
    if (id.isEmpty())
        return {};
    auto [kind, program] = m_kinds.of({.desktopFile = id, .windowClass = id});
    if (kind != ActivePrograms::Kind::Program)
        return {};
    if (program.name == program.id) { // no desktop entry here; the Shell may know one
        if (const QString cleaned = cleanedName(name); !cleaned.isEmpty())
            program.name = cleaned;
    }
    return program;
}

Content ExtensionSource::read(const QByteArray& name, qint64 maxBytes, QDeadlineTimer deadline)
{
    if (!m_connection || m_state.state != RecorderState::Recording)
        return {Outcome::Gone, {}};
    noteRequest(name);
    FileDescriptor readEnd, writeEnd;
    int ends[2];
    if (::pipe2(ends, O_CLOEXEC | O_NONBLOCK) != 0)
        return {Outcome::Gone, {}};
    readEnd.number = ends[0];
    writeEnd.number = ends[1];
    ::fcntl(readEnd.number, F_SETPIPE_SZ, pipeSize); // faster, but not needed
    const QDBusPendingCall call = [&] {
        const QVariant pipe = QVariant::fromValue(QDBusUnixFileDescriptor(writeEnd.number));
        return m_connection->asyncCall(extensionCall(QStringLiteral("Read"), {QString::fromUtf8(name), pipe}), 60'000);
    }();
    writeEnd.close();

    QByteArray data;
    qint64 size = 0;
    QByteArray chunk(chunkSize, Qt::Uninitialized);
    QElapsedTimer silence;
    silence.start();
    const auto overLimit = [&] { return size > maxBytes; };
    while (true) {
        // Asked before the pipe is emptied, so nothing that came before the answer is missed.
        const bool isAnswered = call.isFinished();
        bool hasEnded = false;
        while (true) {
            const ssize_t count = ::read(readEnd.number, chunk.data(), static_cast<size_t>(chunk.size()));
            if (count < 0 && errno == EINTR)
                continue;
            hasEnded = count == 0;
            if (count <= 0)
                break;
            silence.start();
            size += count;
            if (overLimit()) // read on, because the Shell would collect the rest of an X11 program without limit
                data = {};
            else
                data.append(chunk.constData(), count);
            if (!isAnswered && deadline.remainingTime() <= m_times.reserveMs)
                break;
        }
        if (isAnswered) {
            const QDBusMessage reply = call.reply();
            const bool isDone = reply.type() == QDBusMessage::ReplyMessage && reply.arguments().value(0).toString() == u"done";
            if (overLimit())
                return {Outcome::TooLarge, {}};
            if (!isDone)
                return {Outcome::Gone, {}};
            return size == 0 ? Content{Outcome::Empty, {}} : Content{Outcome::Complete, data};
        }
        if (silence.hasExpired(m_times.silenceMs) || deadline.remainingTime() <= m_times.reserveMs) {
            m_connection->send(extensionCall(QStringLiteral("Cancel"), {}));
            return {overLimit() ? Outcome::TooLarge : Outcome::NoAnswer, {}};
        }
        pollfd wait{hasEnded ? -1 : readEnd.number, POLLIN, 0}; // after the end only the answer is missing
        ::poll(&wait, 1, stepMs);
    }
}

void ExtensionSource::call(const QString& method, const QVariantList& values, std::function<void(Answer, const QVariantList&)> answered)
{
    if (!m_connection) {
        QMetaObject::invokeMethod(this, [answered = std::move(answered)] { answered(Answer::Failed, {}); }, Qt::QueuedConnection);
        return;
    }
    auto* const watcher = new QDBusPendingCallWatcher(m_connection->asyncCall(extensionCall(method, values)), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [watcher, answered = std::move(answered)] {
        watcher->deleteLater();
        const QDBusMessage reply = watcher->reply();
        if (reply.type() == QDBusMessage::ReplyMessage)
            answered(Answer::Done, reply.arguments());
        else
            answered(watcher->error().type() == QDBusError::UnknownMethod ? Answer::NotUntilNextLogin : Answer::Failed, {});
    });
}

void ExtensionSource::afterWaitingReports(std::function<void()> done)
{
    // The extension answers in the order of its messages. The first answer comes after a report that is on its way, the
    // second after the one that has waited for the answer to that. `done` waits for the delivery.
    call(QStringLiteral("Cancel"), {}, [this, done = std::move(done)](Answer, const QVariantList&) {
        call(QStringLiteral("Cancel"), {}, [this, done](Answer, const QVariantList&) {
            QMetaObject::invokeMethod(this, done, Qt::QueuedConnection);
        });
    });
}

} // namespace clip::recorder
