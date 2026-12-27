#include "recording.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QProcess>

#include <algorithm>
#include <cstdio>

namespace clip::app {

using namespace handover;

namespace {

constexpr std::size_t maxWaiting = 1'000;
constexpr qint64 maxWaitingBytes = 256 * 1024 * 1024;
constexpr int maxFailures = 3;

qint64 sizeOf(const NewEntry& entry)
{
    qint64 size = 0;
    for (const Format& format : entry.formats)
        size += format.data.size();
    for (const FileDetails& file : entry.files)
        size += file.uri.size();
    return size;
}

// Notes that outlast this program, but not the session, whose number is all that they hold.
enum class Note {
    Paused,
    KeptOut, // the clipboard may still hold what was copied during a pause, or in the last session
    Started
};

QString fileOf(Note note)
{
    const QString folder = QFileInfo(socketPath()).path();
    switch (note) {
    case Note::Paused: return folder + QStringLiteral("/paused");
    case Note::KeptOut: return folder + QStringLiteral("/kept-out");
    case Note::Started: break;
    }
    return folder + QStringLiteral("/started");
}

void setNote(Note note, bool on)
{
    QFile file(fileOf(note));
    if (!on)
        file.remove();
    else if (!file.open(QIODevice::WriteOnly) || file.write(qgetenv("XDG_SESSION_ID")) < 0)
        qWarning("clip: nothing can be noted for the next start: %s", qPrintable(file.errorString()));
}

bool hasNote(Note note)
{
    QFile file(fileOf(note));
    if (!file.open(QIODevice::ReadOnly))
        return false;
    if (file.readAll() == qgetenv("XDG_SESSION_ID"))
        return true;
    file.remove();
    return false;
}

} // namespace

Recording::Recording(HistoryService& service, std::function<bool()> isWindowVisible, Settings settings)
    : m_service(service), m_isWindowVisible(std::move(isWindowVisible)), m_settings(std::move(settings))
{
    m_server.setSocketOptions(QLocalServer::UserAccessOption);
    connect(&m_server, &QLocalServer::newConnection, this, &Recording::connected);
    connect(&m_service, &HistoryService::opened, this, &Recording::historyOpened);
    m_start.setSingleShot(true);
    connect(&m_start, &QTimer::timeout, this, &Recording::startRecorder);
    m_noHello.setSingleShot(true);
    m_noHello.setInterval(5'000);
    connect(&m_noHello, &QTimer::timeout, this, &Recording::recorderCrashed);
    m_again.setSingleShot(true);
    m_again.setInterval(m_settings.saveAgainMs);
    connect(&m_again, &QTimer::timeout, this, &Recording::saveNext);
    m_replace.setSingleShot(true);
    m_replace.setInterval(m_settings.replaceMs);
    connect(&m_replace, &QTimer::timeout, this, &Recording::startNewHistory);
}

Recording::~Recording()
{
    if (m_connection) {
        // Without it the recorder would take this for a crash.
        m_connection->disconnect(this);
        m_connection->send(Goodbye{});
        m_connection->waitUntilWritten();
    }
}

void Recording::start()
{
    const QString path = socketPath();
    QDir().mkdir(QFileInfo(path).path(), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    m_present.paused = hasNote(Note::Paused);
    m_present.keptOut = m_present.paused || hasNote(Note::KeptOut);
    m_present.isLogin = m_isLogin = m_settings.isSessionStart && !hasNote(Note::Started);
    setNote(Note::Started, true);
    QLocalServer::removeServer(path); // this is the only clip, so it is a leftover
    if (!m_server.listen(path))
        qWarning("clip: no socket for the recorder: %s", qPrintable(m_server.errorString()));
}

Recording::State Recording::state() const
{
    if (m_isUnsupported)
        return State::Unsupported;
    if (m_isGivenUp || m_trouble)
        return State::NotWorking;
    return m_present.paused ? State::Paused : State::On;
}

void Recording::dismissReport()
{
    const bool loop = m_report.loop;
    m_report = {};
    m_report.loop = loop;
    emit changed();
}

void Recording::dismissLoop()
{
    m_report.loop = false;
    emit changed();
}

void Recording::setPaused(bool on)
{
    if (on == m_present.paused)
        return;
    setNote(Note::KeptOut, true); // first, so that no moment is without one of them
    setNote(Note::Paused, on);
    m_present = {};
    m_present.paused = on;
    m_present.keptOut = true; // whatever is on the clipboard during the pause
    if (m_connection)
        m_connection->send(Pause{on});
    emit changed();
}

void Recording::finish(int ms)
{
    if (m_finish && m_finish->remainingTime() <= ms)
        return;
    m_finish = QDeadlineTimer(ms);
    m_start.stop(); // one that has been started already is waited for, or nobody would tell it to end
    if (m_connection)
        m_connection->send(Finish{ms});
    m_again.stop();
    m_again.setInterval(250);
    saveNext();
    QTimer::singleShot(ms, this, &Recording::endWhenDone);
    endWhenDone();
}

void Recording::endWhenDone()
{
    if (!m_finish || m_isOver)
        return;
    // A recorder that is still there may have more copies on their way. A running try is not cut off.
    if (m_finish->hasExpired() ? m_isSaving : m_connection || m_noHello.isActive() || !m_waiting.empty())
        return;
    m_isOver = true;
    if (!m_waiting.empty())
        std::fprintf(stderr, "clip: %zu copies could not be saved\n", m_waiting.size());
    emit finished();
}

void Recording::historyOpened(const Result<Opening>& opening)
{
    m_isOpening = false;
    m_replace.stop();
    m_isOpen = opening.ok();
    setTrouble(opening ? std::nullopt : std::optional(opening.error()));
    if (!opening && (opening.error() == StoreError::NewerVersion || opening.error() == StoreError::NotClipHistory))
        return; // copies would wait without hope
    if (!m_finish && !m_connection && !m_isGivenUp && !m_start.isActive() && !m_noHello.isActive())
        m_start.start(m_settings.adoptMs);
    if (m_isOpen)
        saveNext();
    else
        m_again.start();
}

void Recording::startRecorder()
{
    if (m_connection)
        return;
    QProcess recorder;
    recorder.setProgram(m_settings.recorder.isEmpty() ? QCoreApplication::applicationDirPath() + QStringLiteral("/clip-recorder")
                                                      : m_settings.recorder);
    // Never through XWayland, where it would see only a part.
    const QString platform = qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY") ? QStringLiteral("xcb") : QStringLiteral("wayland");
    recorder.setArguments({QStringLiteral("-platform"), m_settings.platform.isEmpty() ? platform : m_settings.platform});
    if (recorder.startDetached())
        m_noHello.start();
    else
        recorderCrashed();
}

void Recording::recorderCrashed()
{
    if (m_finish) {
        endWhenDone();
        return;
    }
    if (m_restarts.allows()) {
        m_start.start(500);
        return;
    }
    m_isGivenUp = true;
    emit changed();
}

void Recording::startRecorderAgain()
{
    m_restarts.forget();
    m_isGivenUp = false;
    emit changed();
    if (!m_connection)
        startRecorder();
}

void Recording::connected()
{
    while (QLocalSocket* socket = m_server.nextPendingConnection()) {
        auto connection = std::make_unique<Connection>(socket);
        if (!connection->isOfThisUser())
            continue;
        if (m_connection) {
            m_connection->disconnect(this);
            m_connection.release()->deleteLater(); // only one recorder can run, so that one has gone
        }
        m_connection = std::move(connection);
        connect(m_connection.get(), &Connection::received, this, [this](const Message& message) {
            take(message);
            emit received(message);
        });
        connect(m_connection.get(), &Connection::closed, this, &Recording::disconnected);
        m_farewell.reset();
    }
}

void Recording::disconnected()
{
    m_connection.release()->deleteLater();
    // What it was reading has not become a copy.
    const std::optional<Stage> reading = std::exchange(m_reading, {});
    if (m_present.paused)
        m_present.keptOut = true;
    else if (reading == Stage::Mark)
        m_present.keptOut = true; // it may be a password
    else if (reading)
        tryFailed();
    if (m_finish)
        endWhenDone();
    else if (m_farewell == Farewell::GaveUp)
        startRecorder();
    else if (!m_farewell || m_isOutdated)
        recorderCrashed();
    else if (!m_isUnsupported)
        m_isGivenUp = true; // it was asked to end, but not from here
    emit changed();
}

void Recording::tryFailed()
{
    m_present.tries = static_cast<quint8>(m_triesBefore + 1);
    // There is no third try. A recorder that has crashed could not say anything.
    if (m_present.tries > 1 && !std::exchange(m_present.isReported, true))
        ++m_report.noAnswer;
}

void Recording::take(const Message& message)
{
    if (std::holds_alternative<Ping>(message))
        m_connection->send(Pong{});
    else
        std::visit([this](const auto& fields) { take(fields); }, message);
}

void Recording::take(const Hello& hello)
{
    if (hello.pid != m_pid) {
        m_pid = hello.pid;
        m_lastNumber = 0;
        m_triesBefore = m_present.tries;
    }
    m_noHello.stop();
    m_start.stop();
    if (std::exchange(m_isGivenUp, false))
        emit changed();
    m_connection->send(m_present);
    m_present.isLogin = false; // for the first recorder only
    // After an update the old one is still running. It hands over what it has and makes room.
    m_isOutdated = hello.version != protocolVersion;
    if (m_isOutdated || m_finish)
        m_connection->send(Finish{m_finish ? static_cast<qint32>(m_finish->remainingTime()) : 5'000});
}

void Recording::take(const Goodbye& goodbye)
{
    m_farewell = goodbye.reason;
}

void Recording::take(const handover::State& state)
{
    // "Not working" needs no more than the recorder's end or the next state.
    if (std::exchange(m_isUnsupported, state.state == RecorderState::Unsupported) != m_isUnsupported)
        emit changed();
}

void Recording::take(const Reading& reading)
{
    m_reading = reading.stage;
    if (m_present.paused)
        return; // begun before the pause; the content stays kept out
    if (m_present.keptOut)
        setNote(Note::KeptOut, false); // another content has come
    if (m_present.fingerprint != reading.fingerprint || !reading.isPresent)
        m_triesBefore = 0;
    if (m_triesBefore == 0)
        m_present.isReported = false;
    m_present.fingerprint = reading.fingerprint;
    m_present.keptOut = false;
}

void Recording::take(const ReadingDone& done)
{
    m_reading.reset();
    if (m_present.paused)
        return;
    m_present.keptOut = done.result == ReadingResult::KeptOut;
    if (std::exchange(m_isLogin, false) && m_present.keptOut)
        setNote(Note::KeptOut, true);
    if (done.result == ReadingResult::Failed) {
        tryFailed();
    } else {
        m_triesBefore = 0;
        m_present.tries = 0;
    }
}

void Recording::take(const Problem& problem)
{
    const int count = static_cast<int>(problem.count);
    if (m_reading && problem.kind != ProblemKind::Loop && problem.kind != ProblemKind::Lost)
        m_present.isReported = true;
    switch (problem.kind) {
    case ProblemKind::TooLarge: m_report.tooLarge += count; break;
    case ProblemKind::FormattingLeftOut: m_report.withoutFormatting += count; break;
    case ProblemKind::NoAnswer: m_report.noAnswer += count; break;
    case ProblemKind::Loop: m_report.loop = true; break;
    case ProblemKind::Lost: m_report.lost += count; break;
    }
    emit changed();
}

Recording::Identity Recording::identityOf(const QList<Format>& formats, const QList<FileDetails>& files,
                                          const std::optional<QSize>& imageSize)
{
    // Not cryptographic, because that would stop the window during a large copy. It never leaves this program.
    std::array<size_t, 2> hash{1, 2};
    const auto add = [&](const QByteArray& data) {
        for (size_t& part : hash)
            part = qHashBits(data.constData(), static_cast<size_t>(data.size()), part);
    };
    if (!files.isEmpty()) {
        for (const FileDetails& file : files)
            add(file.uri + '\n');
        return {EntryType::Files, hash, {}, {}};
    }
    if (formats.isEmpty())
        return {};
    const auto plainText = std::ranges::find_if(formats, [](const Format& format) { return format.name.toLower().startsWith("text/plain"); });
    if (plainText != formats.end()) {
        add(plainText->data);
        return {EntryType::Text, hash, {}, {}};
    }
    const Format& first = formats.first();
    add(first.data);
    if (first.name.toLower().startsWith("image/"))
        return {EntryType::Image, hash, first.name.toLower(), imageSize};
    return {EntryType::Text, hash, {}, {}};
}

bool Recording::Identity::isSameAs(const Identity& other) const
{
    if (type != other.type)
        return false;
    if (type == EntryType::Image && format != other.format)
        return imageSize && imageSize == other.imageSize;
    return content == other.content;
}

void Recording::take(const Copy& copy)
{
    if (copy.number <= m_lastNumber) {
        // It comes again after a break. If it does not wait here any more, only the answer was lost.
        const bool isWaiting = std::ranges::any_of(
            m_waiting, [&](const Waiting& waiting) { return waiting.pid == m_pid && waiting.number == copy.number; });
        if (!isWaiting)
            m_connection->send(Settled{copy.number});
        return;
    }
    m_lastNumber = copy.number;
    if (m_reading)
        m_present.isReported = true; // it is here, if perhaps without formatting
    const Identity identity = identityOf(copy.entry.formats, copy.entry.files, copy.entry.imageSize);
    if (copy.onlyIfNew && m_lastTaken && m_lastTaken->isSameAs(identity)) {
        m_connection->send(Settled{copy.number});
        return;
    }
    const bool isUnknown = copy.onlyIfNew && !m_lastTaken; // the history has to say
    m_lastTaken = identity;
    m_waiting.push_back({++m_lastId, m_pid, copy.number, isUnknown, copy.entry, sizeOf(copy.entry)});
    m_waitingBytes += m_waiting.back().size;
    while (m_waiting.size() > maxWaiting || (m_waitingBytes > maxWaitingBytes && m_waiting.size() > 1))
        dropOldest();
    saveNext();
}

void Recording::dropOldest()
{
    settleFirst();
    ++m_report.lost;
    emit changed();
}

void Recording::settleFirst()
{
    const Waiting& first = m_waiting.front();
    if (m_connection && first.pid == m_pid)
        m_connection->send(Settled{first.number});
    m_waitingBytes -= first.size;
    m_waiting.pop_front();
}

void Recording::saveNext()
{
    if (m_isSaving || m_again.isActive())
        return;
    if (m_finish && (m_waiting.empty() || m_finish->hasExpired())) {
        endWhenDone();
        return;
    }
    if (!m_isOpen) {
        if (m_trouble && !std::exchange(m_isOpening, true))
            m_service.open(this, {});
        return;
    }
    if (m_waiting.empty())
        return;
    if (m_trouble == StoreError::Damaged) {
        if (m_finish || !m_isWindowVisible())
            startNewHistory();
        else if (!m_replace.isActive())
            m_replace.start();
        return;
    }
    m_isSaving = true;
    const Waiting& first = m_waiting.front();
    if (!first.onlyIfNew) {
        save(first);
        return;
    }
    m_service.newest(this, [this, first](const Result<std::optional<Entry>>& newest) {
        if (!newest) {
            savingDone(first.id, newest.error());
            return;
        }
        const std::optional<Entry>& entry = newest.value();
        if (entry && identityOf(entry->formats, entry->files, entry->summary.imageSize)
                         .isSameAs(identityOf(first.entry.formats, first.entry.files, first.entry.imageSize)))
            savingDone(first.id, StoreError::NothingToSave);
        else
            save(first);
    });
}

void Recording::save(const Waiting& copy)
{
    m_service.add(copy.entry, this, [this, id = copy.id](const Result<qint64>& result) { savingDone(id, result); });
}

void Recording::savingDone(quint64 id, const Result<qint64>& result)
{
    m_isSaving = false;
    // Too many others may have pushed it out meanwhile.
    const bool isWaiting = !m_waiting.empty() && m_waiting.front().id == id;
    if (result || result.error() == StoreError::NothingToSave) {
        setTrouble({});
        if (isWaiting)
            settleFirst();
        else if (m_report.lost > 0) // the report may have been dismissed
            --m_report.lost;
        if (result)
            emit saved();
        saveNext();
        return;
    }
    switch (result.error()) {
    case StoreError::Damaged:
        setTrouble(StoreError::Damaged);
        saveNext();
        return;
    case StoreError::Busy:
    case StoreError::DiskFull:
    case StoreError::NoAccess:
        setTrouble(result.error());
        break;
    default:
        if (isWaiting && ++m_waiting.front().failures == maxFailures) {
            settleFirst();
            ++m_report.notSaved;
            emit changed();
            saveNext();
            return;
        }
    }
    m_again.start();
}

void Recording::startNewHistory()
{
    m_replace.stop();
    if (std::exchange(m_isOpening, true))
        return; // twice would put the new one aside too
    m_isOpen = false; // until the answer comes, which everybody gets by the signal
    m_service.replaceDamaged(this, {});
}

void Recording::windowClosed()
{
    if (m_trouble == StoreError::Damaged)
        saveNext();
}

void Recording::setTrouble(std::optional<StoreError> trouble)
{
    if (std::exchange(m_trouble, trouble) != trouble)
        emit changed();
}

} // namespace clip::app
