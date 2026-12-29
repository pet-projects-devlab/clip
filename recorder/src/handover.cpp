#include "handover.hpp"

#include <QDataStream>
#include <QStandardPaths>
#include <QtEndian>

#include <array>

#include <sys/socket.h>
#include <unistd.h>

namespace clip::handover {

namespace {

constexpr auto streamVersion = QDataStream::Qt_6_5;
constexpr int lengthSize = sizeof(quint32);

template <class E>
void readEnum(QDataStream& in, E& value, E last)
{
    quint8 number = 0;
    in >> number;
    if (number < 1 || number > static_cast<quint8>(last))
        in.setStatus(QDataStream::ReadCorruptData);
    value = static_cast<E>(number);
}

template <class E>
    requires std::is_enum_v<E>
void put(QDataStream& out, E value)
{
    out << static_cast<quint8>(value);
}

template <class T, class Write>
void putOptional(QDataStream& out, const std::optional<T>& value, Write write)
{
    out << value.has_value();
    if (value)
        write(*value);
}

template <class T>
void putOptional(QDataStream& out, const std::optional<T>& value)
{
    putOptional(out, value, [&](const T& value) { out << value; });
}

template <class T, class Read>
void takeOptional(QDataStream& in, std::optional<T>& value, Read read)
{
    bool exists = false;
    in >> exists;
    if (exists)
        read(value.emplace());
}

template <class T>
void takeOptional(QDataStream& in, std::optional<T>& value)
{
    takeOptional(in, value, [&](T& value) { in >> value; });
}

// A false count cannot reserve memory, because reading stops with the data.
template <class Read>
void takeList(QDataStream& in, Read read)
{
    quint32 count = 0;
    in >> count;
    for (; count > 0 && in.status() == QDataStream::Ok; --count)
        read();
}

void put(QDataStream& out, const NewEntry& entry)
{
    out << static_cast<quint32>(entry.formats.size());
    for (const Format& format : entry.formats)
        out << format.name << format.data;
    out << static_cast<quint32>(entry.files.size());
    for (const FileDetails& file : entry.files) {
        out << file.uri;
        putOptional(out, file.isFolder);
        putOptional(out, file.size);
        putOptional(out, file.modifiedMs);
    }
    putOptional(out, entry.program, [&](const Program& program) { out << program.id << program.name; });
    putOptional(out, entry.imageSize);
    out << entry.copiedAtMs;
}

void take(QDataStream& in, NewEntry& entry)
{
    takeList(in, [&] {
        Format format;
        in >> format.name >> format.data;
        entry.formats << format;
    });
    takeList(in, [&] {
        FileDetails file;
        in >> file.uri;
        takeOptional(in, file.isFolder);
        takeOptional(in, file.size);
        takeOptional(in, file.modifiedMs);
        entry.files << file;
    });
    takeOptional(in, entry.program, [&](Program& program) { in >> program.id >> program.name; });
    takeOptional(in, entry.imageSize);
    in >> entry.copiedAtMs;
}

void put(QDataStream& out, const Hello& m) { out << m.version << m.pid; }
void take(QDataStream& in, Hello& m) { in >> m.version >> m.pid; }
void put(QDataStream& out, const Welcome& m) { out << m.version << m.paused << m.fingerprint << m.tries << m.keptOut << m.isReported << m.isLogin; }
void take(QDataStream& in, Welcome& m) { in >> m.version >> m.paused >> m.fingerprint >> m.tries >> m.keptOut >> m.isReported >> m.isLogin; }
void put(QDataStream& out, const State& m)
{
    put(out, m.state);
    out << m.reason;
}
void take(QDataStream& in, State& m)
{
    readEnum(in, m.state, RecorderState::Unsupported);
    in >> m.reason;
}
void put(QDataStream& out, const Reading& m)
{
    out << m.fingerprint;
    put(out, m.stage);
    out << m.isPresent;
}
void take(QDataStream& in, Reading& m)
{
    in >> m.fingerprint;
    readEnum(in, m.stage, Stage::Content);
    in >> m.isPresent;
}
void put(QDataStream& out, const ReadingDone& m) { put(out, m.result); }
void take(QDataStream& in, ReadingDone& m) { readEnum(in, m.result, ReadingResult::NotACopy); }
void put(QDataStream& out, const Copy& m)
{
    out << m.number << m.onlyIfNew;
    put(out, m.entry);
}
void take(QDataStream& in, Copy& m)
{
    in >> m.number >> m.onlyIfNew;
    take(in, m.entry);
}
void put(QDataStream& out, const Settled& m) { out << m.number; }
void take(QDataStream& in, Settled& m) { in >> m.number; }
void put(QDataStream& out, const Problem& m)
{
    put(out, m.kind);
    out << m.count;
}
void take(QDataStream& in, Problem& m)
{
    readEnum(in, m.kind, ProblemKind::TooEarly);
    in >> m.count;
}
void put(QDataStream& out, const Pause& m) { out << m.on; }
void take(QDataStream& in, Pause& m) { in >> m.on; }
void put(QDataStream& out, const Finish& m) { out << m.milliseconds; }
void take(QDataStream& in, Finish& m) { in >> m.milliseconds; }
void put(QDataStream&, const Ping&) {}
void take(QDataStream&, Ping&) {}
void put(QDataStream&, const Pong&) {}
void take(QDataStream&, Pong&) {}
void put(QDataStream& out, const Goodbye& m) { put(out, m.reason); }
void take(QDataStream& in, Goodbye& m) { readEnum(in, m.reason, Farewell::GaveUp); }
void put(QDataStream& out, const AreYouCurrent& m) { out << m.number; }
void take(QDataStream& in, AreYouCurrent& m) { in >> m.number; }
void put(QDataStream& out, const Current& m) { out << m.number << m.copy << m.isRefillUnread; }
void take(QDataStream& in, Current& m) { in >> m.number >> m.copy >> m.isRefillUnread; }
void put(QDataStream& out, const Rules& m)
{
    out << static_cast<quint32>(m.excluded.size());
    for (const QString& id : m.excluded)
        out << id;
    out << m.maxBytes << m.areRefillsRead << m.login;
}
void take(QDataStream& in, Rules& m)
{
    takeList(in, [&] { in >> m.excluded.emplace_back(); });
    in >> m.maxBytes >> m.areRefillsRead >> m.login;
}
void put(QDataStream& out, const Naming& m) { out << m.isWorking; }
void take(QDataStream& in, Naming& m) { in >> m.isWorking; }

// An empty message of the type with this number.
std::optional<Message> messageOfType(quint8 type)
{
    return [type]<std::size_t... I>(std::index_sequence<I...>) {
        std::optional<Message> message;
        ((I == type ? void(message.emplace(std::in_place_index<I>)) : void()), ...);
        return message;
    }(std::make_index_sequence<std::variant_size_v<Message>>());
}

std::optional<Message> messageIn(const QByteArray& body)
{
    QDataStream in(body);
    in.setVersion(streamVersion);
    quint8 type = 0;
    in >> type;
    std::optional<Message> message = messageOfType(type);
    if (!message || in.status() != QDataStream::Ok)
        return std::nullopt;
    std::visit([&](auto& fields) { take(in, fields); }, *message);
    return in.status() == QDataStream::Ok && in.atEnd() ? message : std::nullopt;
}

} // namespace

QByteArray frameOf(const Message& message)
{
    QByteArray frame(lengthSize, Qt::Uninitialized);
    QDataStream out(&frame, QIODevice::Append);
    out.setVersion(streamVersion);
    out << static_cast<quint8>(message.index());
    std::visit([&](const auto& fields) { put(out, fields); }, message);
    qToBigEndian(static_cast<quint32>(frame.size() - lengthSize), frame.data());
    return frame;
}

QString socketPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + QStringLiteral("/clip/recorder.sock");
}

Connection::Connection(QLocalSocket* socket, QObject* parent) : QObject(parent), m_socket(socket)
{
    m_socket->setParent(this);
    connect(m_socket, &QLocalSocket::readyRead, this, &Connection::read);
    connect(m_socket, &QLocalSocket::disconnected, this, &Connection::end);
    // What has arrived before this object existed; later, so that somebody can listen.
    QMetaObject::invokeMethod(this, &Connection::read, Qt::QueuedConnection);
}

Connection::~Connection()
{
    m_hasEnded = true; // nobody wants to hear of it any more
}

void Connection::send(const Message& message)
{
    if (!m_hasEnded)
        m_socket->write(frameOf(message));
}

void Connection::close()
{
    m_socket->disconnectFromServer();
}

void Connection::waitUntilWritten()
{
    while (m_socket->bytesToWrite() > 0 && m_socket->waitForBytesWritten(1'000)) {}
}

bool Connection::isOfThisUser() const
{
    ucred partner{};
    socklen_t size = sizeof partner;
    return ::getsockopt(static_cast<int>(m_socket->socketDescriptor()), SOL_SOCKET, SO_PEERCRED, &partner, &size) == 0
        && partner.uid == ::getuid();
}

void Connection::read()
{
    while (!m_hasEnded && m_socket->bytesAvailable() >= lengthSize) {
        std::array<char, lengthSize> head{};
        m_socket->peek(head.data(), lengthSize);
        const auto length = qFromBigEndian<quint32>(head.data());
        if (length == 0 || length > maxFrame) {
            m_socket->abort();
            end();
            return;
        }
        if (m_socket->bytesAvailable() < lengthSize + static_cast<qint64>(length))
            return;
        m_socket->skip(lengthSize);
        const std::optional<Message> message = messageIn(m_socket->read(length));
        if (!message) {
            m_socket->abort();
            end();
            return;
        }
        emit received(*message);
    }
}

void Connection::end()
{
    if (m_hasEnded)
        return;
    read(); // what came with the end
    if (std::exchange(m_hasEnded, true))
        return;
    emit closed();
}

} // namespace clip::handover
