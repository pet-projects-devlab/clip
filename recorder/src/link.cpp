#include "link.hpp"

#include <QCoreApplication>
#include <QFile>
#include <QProcess>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <thread>

#include <unistd.h>

namespace clip::recorder {

using namespace handover;

namespace {

constexpr qint64 maxMemory = 512 * 1024 * 1024; // more than before the reading

qint64 usedMemory()
{
    QFile file(QStringLiteral("/proc/self/statm"));
    if (!file.open(QIODevice::ReadOnly))
        return 0;
    return file.readAll().split(' ').value(1).toLongLong() * ::sysconf(_SC_PAGESIZE);
}

} // namespace

Link::Link() : m_reconnect(this), m_startClip(this), m_alone(this), m_watch(this)
{
    m_reconnect.setSingleShot(true);
    m_reconnect.setInterval(200);
    connect(&m_reconnect, &QTimer::timeout, this, &Link::connectToClip);
    // At the end of the session this program's display goes away in the same moment, and with it this program.
    m_startClip.setSingleShot(true);
    connect(&m_startClip, &QTimer::timeout, this, &Link::startClip);
    // One that is started while clip ends would else stay behind. clip listens before it starts a recorder, so also one that
    // stands still is reached.
    m_alone.setSingleShot(true);
    m_alone.setInterval(timeFor("alone", 10'000));
    connect(&m_alone, &QTimer::timeout, this, &Link::end);
    m_watch.setInterval(100);
    connect(&m_watch, &QTimer::timeout, this, &Link::watch);
}

Link::~Link() = default;

void Link::start()
{
    m_watch.start();
    m_alone.start();
    connectToClip();
}

void Link::finish(int ms)
{
    if (m_finish && m_finish->remainingTime() <= ms)
        return;
    m_finish = QDeadlineTimer(ms);
    m_startClip.stop();
    emit pauseChanged(true);
    // Later, so that the messages of the reader's thread that are on their way go first.
    QMetaObject::invokeMethod(this, &Link::endWhenDone, Qt::QueuedConnection);
}

void Link::endWhenDone()
{
    if (!m_finish || m_isOver)
        return;
    std::size_t waiting = 0;
    {
        const std::scoped_lock lock(m_mutex);
        waiting = m_copies.all().size();
        if ((waiting > 0 || m_current) && !m_finish->hasExpired())
            return;
    }
    if (waiting > 0 && !m_connection) // else clip says it
        std::fprintf(stderr, "clip-recorder: %zu copies could not be saved\n", waiting);
    end();
}

void Link::end()
{
    if (std::exchange(m_isOver, true))
        return;
    m_startClip.stop();
    if (m_connection) {
        m_connection->send(Goodbye{Farewell::Ended});
        m_connection->waitUntilWritten();
    }
    emit finished();
    // If the reader is stuck, nothing else would end this program.
    QTimer::singleShot(500, this, [] { ::_exit(0); });
}

void Link::connectToClip()
{
    if (m_isOver)
        return;
    auto* socket = new QLocalSocket;
    connect(socket, &QLocalSocket::connected, this, [this, socket] { connected(std::make_unique<Connection>(socket)); });
    connect(socket, &QLocalSocket::errorOccurred, this, [this, socket] {
        if (m_connection)
            return; // that is Connection's
        socket->deleteLater();
        m_reconnect.start();
    });
    socket->connectToServer(socketPath());
}

void Link::startClip()
{
    if (!m_restarts.allows())
        return; // the copies wait here for a clip that somebody else starts
    QProcess::startDetached(programFolder() + QStringLiteral("/clip"), {QStringLiteral("--background")});
    m_startClip.start(5'000); // unless it connects before
}

void Link::connected(std::unique_ptr<Connection> connection)
{
    if (!connection->isOfThisUser()) {
        connection.release()->deleteLater();
        m_reconnect.start();
        return;
    }
    m_connection = std::move(connection);
    connect(m_connection.get(), &Connection::received, this, &Link::take);
    connect(m_connection.get(), &Connection::closed, this, &Link::disconnected);
    m_startClip.stop();
    m_alone.stop();
    m_connection->send(Hello{protocolVersion, QCoreApplication::applicationPid()});
}

void Link::disconnected()
{
    m_isWelcomed = false;
    m_hasRules = false;
    {
        const std::scoped_lock lock(m_mutex);
        m_isClipAway = true;
        // clip may have ended before it could take this in.
        if (m_lastDone ? m_lastDone->result == ReadingResult::KeptOut : m_lastReading && m_lastReading->stage == Stage::Mark)
            noteWhileAway(true);
    }
    m_connection.release()->deleteLater(); // it is just telling us
    if (m_wasWelcomed && !m_finish && !m_isOver)
        m_startClip.start(1'000);
    m_reconnect.start();
}

void Link::take(const Message& message)
{
    if (const auto* rules = std::get_if<Rules>(&message)) {
        m_hasRules = true;
        emit rulesChanged(*rules); // first, so that a reading that begins now has them, or is marked below
        const std::scoped_lock lock(m_mutex);
        m_login = rules->login;
        if (std::exchange(m_excluded, rules->excluded) != rules->excluded && m_current)
            m_current->areRulesNew = true;
    } else if (const auto* welcome = std::get_if<Welcome>(&message)) {
        m_isWelcomed = true;
        sendEverything();
        if (!m_hasRules && !m_wasWelcomed)
            return; // an older clip, which ends this recorder next
        if (!std::exchange(m_wasWelcomed, true)) {
            {
                const std::scoped_lock lock(m_mutex);
                m_known = *welcome;
            }
            emit welcomed(*welcome);
        } else {
            emit pauseChanged(welcome->paused || m_finish);
        }
    } else if (const auto* settled = std::get_if<Settled>(&message)) {
        const std::scoped_lock lock(m_mutex);
        m_copies.settle(settled->number);
        if (m_finish)
            QMetaObject::invokeMethod(this, &Link::endWhenDone, Qt::QueuedConnection);
    } else if (const auto* pause = std::get_if<Pause>(&message)) {
        emit pauseChanged(pause->on || m_finish);
    } else if (const auto* finish = std::get_if<Finish>(&message)) {
        this->finish(finish->milliseconds);
    } else if (const auto* question = std::get_if<AreYouCurrent>(&message)) {
        emit currentAsked(question->number);
    } else if (std::holds_alternative<Goodbye>(message)) {
        end();
    } else if (std::holds_alternative<Ping>(message)) {
        send(Pong{});
    } else if (std::holds_alternative<Pong>(message)) {
        const std::scoped_lock lock(m_mutex);
        if (!m_hasGivenUp)
            return;
        m_connection->send(Goodbye{Farewell::GaveUp});
        m_connection->waitUntilWritten();
        ::_exit(3); // the reader's thread cannot be ended in any other way
    }
}

void Link::send(const Message& message)
{
    if (!m_isWelcomed)
        return;
    if (!m_hasRules) {
        const auto* done = std::get_if<ReadingDone>(&message);
        const auto* problem = std::get_if<Problem>(&message);
        if (done && done->result == ReadingResult::NotACopy) {
            m_connection->send(ReadingDone{ReadingResult::KeptOut});
            return;
        }
        if (std::holds_alternative<Naming>(message) || (problem && problem->kind == ProblemKind::TooEarly))
            return;
    }
    m_connection->send(message);
}

void Link::sendEverything()
{
    std::deque<Copy> copies;
    std::map<ProblemKind, quint32> problems;
    if (m_naming)
        send(Naming{*m_naming});
    {
        const std::scoped_lock lock(m_mutex);
        m_isClipAway = false;
        if (m_state)
            send(*m_state);
        if (m_lastReading)
            send(*m_lastReading);
        if (m_lastDone)
            send(*m_lastDone);
        copies = m_copies.all();
        problems = std::exchange(m_problems, {});
        if (m_hasGivenUp)
            QMetaObject::invokeMethod(this, [this] { send(Ping{}); }, Qt::QueuedConnection);
    }
    for (const Copy& copy : copies)
        send(copy);
    for (const auto& [kind, count] : problems)
        send(Problem{kind, count});
}

std::unique_lock<std::mutex> Link::lockUnlessGivenUp()
{
    std::unique_lock lock(m_mutex);
    if (m_hasGivenUp) {
        lock.unlock();
        while (true) // the process is about to end; what comes now would be too late
            std::this_thread::sleep_for(std::chrono::hours(1));
    }
    return lock;
}

void Link::setState(const State& state)
{
    const auto lock = lockUnlessGivenUp();
    m_state = state;
    QMetaObject::invokeMethod(this, [this, state] { send(state); }, Qt::QueuedConnection);
}

void Link::setNaming(bool isWorking)
{
    if (m_naming == isWorking)
        return;
    m_naming = isWorking;
    send(Naming{isWorking});
}

void Link::readingBegins(const QByteArray& fingerprint, Stage stage, QDeadlineTimer deadline, bool isPresent)
{
    const auto lock = lockUnlessGivenUp();
    if (!m_current)
        m_current = Current{deadline, usedMemory(), isPresent, isPresent && m_known.isReported && m_known.fingerprint == fingerprint, {}, {}, false, {}};
    m_lastReading = Reading{fingerprint, stage, isPresent};
    m_lastDone.reset();
    noteWhileAway(stage == Stage::Mark); // it may be a password, or from an excluded program
    QMetaObject::invokeMethod(this, [this, reading = *m_lastReading] { send(reading); }, Qt::QueuedConnection);
}

void Link::readSoFar(const NewEntry& entry)
{
    const auto lock = lockUnlessGivenUp();
    if (m_current)
        m_current->soFar = entry;
}

void Link::programsKnown(const QStringList& ids)
{
    const auto lock = lockUnlessGivenUp();
    if (m_current)
        m_current->programs = ids;
}

bool Link::isKeptOutNow() const
{
    if (!m_current->areRulesNew || m_excluded.isEmpty())
        return false;
    return !m_current->programs
        || std::ranges::any_of(*m_current->programs, [&](const QString& id) { return m_excluded.contains(id, Qt::CaseInsensitive); });
}

void Link::noteWhileAway(bool isKeptOut)
{
    if (m_isClipAway && m_login)
        noteKeptOut(*m_login, isKeptOut);
}

Link::Ended Link::readingEnds(ReadingResult result, const std::optional<NewEntry>& entry, bool onlyIfNew)
{
    const auto lock = lockUnlessGivenUp();
    const bool isKeptOut = m_current && result != ReadingResult::NotACopy && isKeptOutNow();
    if (m_current && !isKeptOut) {
        for (const ProblemKind kind : std::as_const(m_current->problems))
            count(kind, 1);
    }
    m_current.reset();
    // The copy goes first: if this process ends in between, the content is read once more, which does no harm.
    const quint64 number = entry && !isKeptOut ? keep(*entry, onlyIfNew) : 0;
    m_lastDone = ReadingDone{isKeptOut ? ReadingResult::KeptOut : result};
    noteWhileAway(m_lastDone->result == ReadingResult::KeptOut);
    QMetaObject::invokeMethod(this, [this, done = *m_lastDone] { send(done); }, Qt::QueuedConnection);
    return {number, isKeptOut};
}

void Link::answerCurrent(quint64 question, const PresentCopy& present)
{
    const auto lock = lockUnlessGivenUp();
    QMetaObject::invokeMethod(this, [this, answer = handover::Current{question, present.copy, present.isRefillUnread}] { send(answer); }, Qt::QueuedConnection);
}

void Link::problem(ProblemKind kind)
{
    const auto lock = lockUnlessGivenUp();
    if (!m_current || kind == ProblemKind::Loop)
        count(kind, 1);
    else if (!m_current->isReported)
        m_current->problems << kind; // nothing is told of a program that is excluded meanwhile
}

quint64 Link::keep(const NewEntry& entry, bool onlyIfNew)
{
    const Copy copy{++m_lastNumber, onlyIfNew, entry};
    // While clip is there it has them too, keeps the same limit and counts what it drops.
    const int dropped = m_copies.add(copy);
    if (dropped > 0 && m_isClipAway)
        count(ProblemKind::Lost, dropped);
    QMetaObject::invokeMethod(this, [this, copy] { send(copy); }, Qt::QueuedConnection);
    return copy.number;
}

void Link::count(ProblemKind kind, int number)
{
    m_problems[kind] += static_cast<quint32>(number);
    QMetaObject::invokeMethod(this, [this] {
        if (!m_isWelcomed)
            return;
        std::map<ProblemKind, quint32> problems;
        {
            const std::scoped_lock lock(m_mutex);
            problems = std::exchange(m_problems, {});
        }
        for (const auto& [kind, count] : problems)
            send(Problem{kind, count});
    }, Qt::QueuedConnection);
}

void Link::watch()
{
    endWhenDone();
    const std::scoped_lock lock(m_mutex);
    if (!m_current || m_hasGivenUp)
        return;
    const bool isTooLarge = usedMemory() - m_current->memoryBefore > maxMemory;
    if (!isTooLarge && !m_current->deadline.hasExpired())
        return;
    m_hasGivenUp = true;
    if (isKeptOutNow()) { // the next recorder must not try it again
        m_lastDone = ReadingDone{ReadingResult::KeptOut};
        QMetaObject::invokeMethod(this, [this, done = *m_lastDone] { send(done); }, Qt::QueuedConnection);
    } else {
        for (const ProblemKind kind : std::as_const(m_current->problems))
            count(kind, 1);
        if (m_current->soFar)
            keep(*m_current->soFar, m_current->isPresent);
        if (!m_current->isReported && (isTooLarge || !m_current->soFar))
            count(!isTooLarge ? ProblemKind::NoAnswer : m_current->soFar ? ProblemKind::FormattingLeftOut : ProblemKind::TooLarge, 1);
    }
    // Behind the messages above; the answer means that clip has everything.
    QMetaObject::invokeMethod(this, [this] { send(Ping{}); }, Qt::QueuedConnection);
}

} // namespace clip::recorder
