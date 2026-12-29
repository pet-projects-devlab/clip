#include "recording.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QSaveFile>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>

namespace clip::app {

using namespace handover;

namespace {

constexpr std::size_t maxWaiting = 1'000;
constexpr qint64 maxWaitingBytes = 256 * 1024 * 1024;
constexpr int maxFailures = 3;
const int quietMs = handover::timeFor("quiet", 3'000);
constexpr int noteMs = 1'000; // for the question before another version takes over
constexpr std::size_t maxTaken = 50; // the clipboard can only have one of the last

qint64 sizeOf(const NewEntry& entry)
{
    qint64 size = 0;
    for (const Format& format : entry.formats)
        size += format.data.size();
    for (const FileDetails& file : entry.files)
        size += file.uri.size();
    return size;
}

// Whether the history will call it a picture: a browser offers formatted text beside one, and that does not count.
bool isPicture(const NewEntry& copy)
{
    const auto has = [&](const char* kind) {
        return std::ranges::any_of(copy.formats, [&](const Format& format) {
            return !format.data.isEmpty() && format.name.trimmed().toLower().startsWith(kind);
        });
    };
    return copy.files.isEmpty() && has("image/") && !has("text/plain");
}

bool isIn(const HistoryStore::Range& range, qint64 ms, bool picture, const std::optional<Program>& program)
{
    return (!range.fromMs || ms >= *range.fromMs) && (!range.toMs || ms < *range.toMs) && (!range.picturesOnly || picture)
        && (range.programIds.isEmpty() || (program && range.programIds.contains(program->id, Qt::CaseInsensitive)));
}

// Names of notes.
const QString pausedNote = QStringLiteral("paused");
const QString startedNote = QStringLiteral("started");

constexpr qint64 longestPauseMs = 24 * 3'600'000;

// The end of a pause, by a clock that starts with the computer. An older clip does not know it and sees a pause without an end.
QString pauseEndFile() { return QFileInfo(socketPath()).path() + QStringLiteral("/paused-until"); }

void writePauseEnd(std::optional<qint64> end)
{
    const QString path = pauseEndFile();
    if (end) {
        QSaveFile file(path);
        if (file.open(QIODevice::WriteOnly) && file.write(QByteArray::number(*end) + '\n') > 0 && file.commit())
            return;
        qWarning("clip: the end of the pause cannot be noted: %s", qPrintable(file.errorString()));
    }
    QFile::remove(path);
}

// Nothing if it cannot be a noted one.
std::optional<qint64> readPauseEnd(qint64 now)
{
    QFile file(pauseEndFile());
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const QByteArray line = file.read(100);
    bool isNumber = false;
    const qint64 end = line.chopped(line.endsWith('\n') ? 1 : 0).toLongLong(&isNumber);
    if (!line.endsWith('\n') || !isNumber || end < 0 || end - now > longestPauseMs)
        return {};
    return end;
}

} // namespace

qint64 awakeMs()
{
    timespec now {};
    ::clock_gettime(CLOCK_BOOTTIME, &now);
    return now.tv_sec * 1'000LL + now.tv_nsec / 1'000'000;
}

Recording::Recording(HistoryService& service, std::function<bool()> isWindowVisible, Settings settings)
    : m_service(service), m_isWindowVisible(std::move(isWindowVisible)), m_settings(std::move(settings)),
      m_notes(m_settings.bus), m_extension(m_settings.extension, m_settings.bus)
{
    m_isAfterUpdate = m_settings.isAfterUpdate;
    connect(&m_extension, &GnomeExtension::changed, this, &Recording::changed);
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
    m_older.setSingleShot(true);
    m_older.setInterval(m_settings.olderMs);
    connect(&m_older, &QTimer::timeout, this, [this] {
        m_isExtensionOlder = true;
        emit changed();
    });
    m_replace.setSingleShot(true);
    m_replace.setInterval(m_settings.replaceMs);
    connect(&m_replace, &QTimer::timeout, this, &Recording::startNewHistory);
    m_namesMissing.setSingleShot(true);
    m_namesMissing.setInterval(m_settings.namesMissingMs);
    connect(&m_namesMissing, &QTimer::timeout, this, [this] {
        m_areNamesMissing = true;
        emit changed();
    });
    m_pauseCheck.setSingleShot(true);
    m_pauseCheck.setTimerType(Qt::PreciseTimer);
    connect(&m_pauseCheck, &QTimer::timeout, this, &Recording::checkPause);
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
    m_present.paused = m_notes.has(pausedNote);
    m_present.keptOut = m_present.paused || m_notes.has(QLatin1StringView(handover::keptOutNote));
    if (m_present.keptOut)
        noteKeptOut(true);
    if (m_present.paused) {
        m_pauseEnd = readPauseEnd(m_settings.awakeMs());
        checkPause();
    }
    const bool isFirst = !m_notes.has(startedNote); // in this login
    m_present.isLogin = m_settings.isSessionStart && isFirst;
    if (isFirst)
        m_notes.set(QLatin1StringView(refillNote), true);
    m_notes.set(startedNote, true);
    if (m_present.paused)
        forbidRefills(); // Klipper keeps what is copied while nobody watches
    QLocalServer::removeServer(path); // this is the only clip, so it is a leftover
    if (!m_server.listen(path))
        qWarning("clip: no socket for the recorder: %s", qPrintable(m_server.errorString()));
}

Recording::State Recording::state() const
{
    if (m_isUnsupported)
        return State::Unsupported;
    if (m_isGivenUp || m_trouble || m_extension.reason())
        return State::NotWorking;
    if (m_present.paused)
        return State::Paused;
    return m_extension.isMissed() ? State::Starting : State::On;
}

void Recording::setDesktopConnected(bool on)
{
    m_isDesktopConnected = on;
    judgeExtension();
}

// Behind the lock screen the extension is gone as a whole, and that is no sign of its age.
void Recording::judgeExtension()
{
    if (m_isDesktopConnected == false && m_isExtensionThere) {
        if (!m_isExtensionOlder && !m_older.isActive())
            m_older.start();
        return;
    }
    m_older.stop();
    if (std::exchange(m_isExtensionOlder, false))
        emit changed();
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

std::optional<QDateTime> Recording::pausedUntil() const
{
    if (!m_present.paused || !m_pauseEnd)
        return {};
    return QDateTime::fromMSecsSinceEpoch(m_settings.wallMs() + *m_pauseEnd - m_settings.awakeMs());
}

void Recording::pauseFor(std::optional<std::chrono::minutes> length)
{
    m_pauseEnd.reset();
    if (length)
        m_pauseEnd = m_settings.awakeMs() + std::chrono::milliseconds(*length).count();
    writePauseEnd(m_pauseEnd); // first, or a pause that begins would have none for a moment
    if (m_present.paused)
        emit changed();
    else
        switchPause(true);
    checkPause();
}

// Qt's timers stand still while the computer sleeps, so the clock is looked at now and then.
void Recording::checkPause()
{
    if (!m_pauseEnd || !m_present.paused || m_finish) // when Clip ends, the next start does it
        return;
    const qint64 left = *m_pauseEnd - m_settings.awakeMs();
    if (left <= 0) {
        setPaused(false);
        return;
    }
    const QDateTime end = *pausedUntil();
    if (!m_shownPauseEnd.isValid() || std::abs(m_shownPauseEnd.msecsTo(end)) > 1'000) { // somebody has set the clock
        m_shownPauseEnd = end;
        emit changed();
    }
    m_pauseCheck.start(static_cast<int>(std::min<qint64>(left, m_settings.pauseCheckMs)));
}

void Recording::setPaused(bool on)
{
    if (on) {
        if (!m_present.paused || m_pauseEnd)
            pauseFor({});
        return;
    }
    if (!m_present.paused)
        return;
    m_pauseCheck.stop();
    m_pauseEnd.reset();
    switchPause(false);
    writePauseEnd({}); // last, or the pause would have no end for a moment
}

void Recording::switchPause(bool on)
{
    noteKeptOut(true); // first, so that no moment is without one of them
    if (on && !m_connection)
        forbidRefills(); // else the recorder does it at the first copy
    m_notes.set(pausedNote, on);
    m_present = {};
    m_present.paused = on;
    m_present.keptOut = true; // whatever is on the clipboard during the pause
    if (m_connection)
        m_connection->send(Pause{on});
    emit changed();
}

void Recording::noteKeptOut(bool on)
{
    if (std::exchange(m_isKeptOutNoted, on) != on)
        m_notes.set(QLatin1StringView(handover::keptOutNote), on);
}

void Recording::setRules(const Rules& rules)
{
    if (m_rules == rules)
        return;
    // A program that is added may have copied before; not at the start, when the list is only read.
    if (m_server.isListening() && std::ranges::any_of(rules.excluded, [&](const QString& id) { return !m_rules.excluded.contains(id, Qt::CaseInsensitive); }))
        forbidRefills();
    m_rules = rules;
    if (m_connection && m_canAnswer)
        sendRules();
}

void Recording::sendRules()
{
    Rules rules = m_rules;
    rules.areRefillsRead = m_notes.hasForSure(QLatin1StringView(refillNote));
    rules.login = m_notes.login();
    m_connection->send(rules);
}

void Recording::forget(const HistoryStore::Range& range, qint64 nowMs)
{
    const auto isMeant = [&](const Waiting& copy) { return isIn(range, copy.entry.copiedAtMs, isPicture(copy.entry), copy.entry.program); };
    if (m_isSaving) {
        const auto saving = std::ranges::find(m_waiting, m_savingId, &Waiting::id);
        m_isForgotten = m_isForgotten || saving == m_waiting.end() || isMeant(*saving);
    }
    QList<quint64> lost;
    for (auto copy = m_waiting.begin(); copy != m_waiting.end();) {
        if ((m_isSaving && copy->id == m_savingId) || !isMeant(*copy)) {
            ++copy;
            continue;
        }
        if (m_connection && copy->pid == m_pid)
            m_connection->send(Settled{copy->number});
        m_waitingBytes -= copy->size;
        lost << copy->id;
        copy = m_waiting.erase(copy);
    }
    for (const quint64 id : std::as_const(lost))
        noteLost(id);
    m_forgotten << std::pair(range, nowMs);
    if (m_forgotten.size() > 20)
        m_forgotten.removeFirst();

    if (!m_lastTaken || isIn(range, m_lastTakenMs, m_isLastTakenPicture, m_lastTakenProgram)) {
        noteKeptOut(true);
        m_present.keptOut = true;
    }
    forgetTrouble();
    emit changed();
    endWhenDone();
}

// When nothing waits, nothing is left that could show whether the reason is gone; the next copy will.
void Recording::forgetTrouble()
{
    if (m_isOpen && m_waiting.empty() && m_trouble != StoreError::Damaged)
        setTrouble({});
}

void Recording::awaitHistory()
{
    m_replace.stop();
    m_isOpen = false;
    m_isOpening = true;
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

void Recording::handOver(int ms)
{
    m_isHandingOver = true;
    finish(ms);
}

bool Recording::isAtWork() const
{
    if (m_trouble == StoreError::NewerVersion || m_trouble == StoreError::NotClipHistory)
        return false;
    return m_trouble || !m_isOpen || m_reading || m_isSaving || !m_waiting.empty() || !m_quiet.hasExpired() || m_start.isActive() || m_noHello.isActive();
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
    if (m_isHandingOver)
        noteForNext();
    else
        emit finished();
}

// What is on the clipboard now was kept out, or its entry has been deleted since: the next Clip must not record it. In doubt
// it is left out, too.
void Recording::noteForNext()
{
    const auto end = [this, isDone = std::make_shared<bool>(false)](bool isKeptOut) {
        if (std::exchange(*isDone, true))
            return;
        if (isKeptOut)
            noteKeptOut(true);
        emit finished();
    };
    if (m_present.keptOut || !m_lastTaken || !m_isOpen) {
        end(m_present.keptOut);
        return;
    }
    QTimer::singleShot(noteMs, this, [end] { end(true); });
    m_service.newest(this, [this, end](const Result<std::optional<Entry>>& newest) {
        const std::optional<Entry> entry = newest ? newest.value() : std::nullopt;
        end(!entry || !identityOf(entry->formats, entry->files, entry->summary.imageSize).isSameAs(*m_lastTaken));
    });
}

void Recording::historyOpened(const Result<Opening>& opening)
{
    m_isOpening = false;
    m_replace.stop();
    m_isOpen = opening.ok();
    std::erase_if(m_taken, [](const Taken& taken) { return taken.entry.has_value(); }); // in a new one the numbers begin again
    setTrouble(opening ? std::nullopt : std::optional(opening.error()));
    if (!opening && (opening.error() == StoreError::NewerVersion || opening.error() == StoreError::NotClipHistory))
        return; // copies would wait without hope
    if (!m_finish && !m_connection && !m_isGivenUp && !m_start.isActive() && !m_noHello.isActive())
        m_start.start(std::exchange(m_isAfterUpdate, false) ? 0 : m_settings.adoptMs);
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
    recorder.setProgram(m_settings.files                 ? m_settings.files->ownRecorder()
                        : m_settings.recorder.isEmpty() ? QCoreApplication::applicationDirPath() + QStringLiteral("/clip-recorder")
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
        m_canAnswer = false; // until it has said its version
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
    m_canAnswer = false;
    m_isExtensionThere = false;
    judgeExtension();
    m_namesMissing.stop();
    m_areNamesWorking = m_areNamesMissing = false;
    answer([](const Question& question) { return !question.id; }, {});
    // What it was reading has not become a copy.
    const std::optional<Stage> reading = std::exchange(m_reading, {});
    if (m_present.paused) {
        m_present.keptOut = true;
        forbidRefills(); // nobody sees what is copied until the next one is there
    } else if (reading == Stage::Mark) { // it may be a password, or from an excluded program
        m_present.keptOut = true;
        noteKeptOut(true);
        forbidRefills();
    } else if (reading)
        tryFailed();
    if (m_finish)
        endWhenDone();
    else if (m_farewell == Farewell::GaveUp || (m_farewell && m_isForeign))
        startRecorder(); // which is that of this version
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
    // After an update the old one is still running. It hands over what it has and makes room.
    m_isForeign = m_settings.files && m_settings.files->isForeignRecorder(hello.pid);
    m_isOutdated = m_isForeign || hello.version != protocolVersion;
    if (hello.version == protocolVersion) // else it would end the connection, and its copies would be lost
        sendRules();
    m_connection->send(m_present);
    m_present.isLogin = false; // for the first recorder only
    m_canAnswer = !m_isOutdated;
    if (m_isOutdated || m_finish)
        m_connection->send(Finish{m_finish ? static_cast<qint32>(m_finish->remainingTime()) : 5'000});
}

void Recording::take(const Goodbye& goodbye)
{
    m_farewell = goodbye.reason;
}

void Recording::take(const handover::State& state)
{
    m_extension.setCode(state.state == RecorderState::NotWorking ? state.reason : QString());
    m_isExtensionThere = state.state == RecorderState::Recording;
    judgeExtension();
    const bool isUnsupported = state.state == RecorderState::Unsupported;
    const bool doesNotFitQt = state.state == RecorderState::Recording && state.reason == handover::otherQt;
    if (isUnsupported == m_isUnsupported && doesNotFitQt == m_doesNotFitQt)
        return;
    m_isUnsupported = isUnsupported;
    m_doesNotFitQt = doesNotFitQt;
    emit changed();
}

void Recording::take(const Naming& naming)
{
    m_areNamesWorking = naming.isWorking;
    if (naming.isWorking) {
        m_namesMissing.stop();
        m_areNamesMissing = false;
        emit changed();
    } else if (!m_areNamesMissing && !m_namesMissing.isActive()) {
        m_namesMissing.start();
    }
}

void Recording::take(const Reading& reading)
{
    m_reading = reading.stage;
    if (m_present.paused)
        return; // begun before the pause; the content stays kept out
    if (reading.stage == Stage::Mark)
        m_isCopyCleared = false;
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
    m_quiet.setRemainingTime(quietMs);
    if (m_present.paused)
        return;
    const bool isCleared = std::exchange(m_isCopyCleared, false);
    m_present.keptOut = isCleared || done.result == ReadingResult::KeptOut || done.result == ReadingResult::NotACopy;
    noteKeptOut(isCleared || done.result == ReadingResult::KeptOut); // only now, so that no moment is without it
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
    if (m_reading && problem.kind != ProblemKind::Loop && problem.kind != ProblemKind::Lost && problem.kind != ProblemKind::TooEarly)
        m_present.isReported = true;
    switch (problem.kind) {
    case ProblemKind::TooLarge: m_report.tooLarge += count; break;
    case ProblemKind::FormattingLeftOut: m_report.withoutFormatting += count; break;
    case ProblemKind::NoAnswer: m_report.noAnswer += count; break;
    case ProblemKind::Loop: m_report.loop = true; break;
    case ProblemKind::Lost: m_report.lost += count; break;
    case ProblemKind::TooEarly: m_report.tooEarly += count; break;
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
    if (m_taken.size() == maxTaken)
        m_taken.pop_front();
    const Identity identity = identityOf(copy.entry.formats, copy.entry.files, copy.entry.imageSize);
    if (copy.onlyIfNew && m_lastTaken && m_lastTaken->isSameAs(identity)) {
        const auto last = std::ranges::find(m_taken, m_lastTakenId, &Taken::id);
        if (last != m_taken.end())
            m_taken.push_back({m_pid, copy.number, last->id, last->entry});
        m_connection->send(Settled{copy.number});
        return;
    }
    const bool isUnknown = copy.onlyIfNew && !m_lastTaken; // the history has to say
    m_lastTaken = identity;
    m_lastTakenMs = copy.entry.copiedAtMs;
    m_isLastTakenPicture = isPicture(copy.entry);
    m_lastTakenProgram = copy.entry.program;
    if (std::ranges::any_of(m_forgotten, [&](const auto& cleared) {
            return m_lastTakenMs < cleared.second && isIn(cleared.first, m_lastTakenMs, m_isLastTakenPicture, m_lastTakenProgram);
        })) {
        m_isCopyCleared = true;
        noteKeptOut(true);
        m_connection->send(Settled{copy.number});
        return;
    }
    m_waiting.push_back({++m_lastId, m_pid, copy.number, isUnknown, copy.entry, sizeOf(copy.entry)});
    m_waitingBytes += m_waiting.back().size;
    m_lastTakenId = m_lastId;
    m_taken.push_back({m_pid, copy.number, m_lastId, {}});
    while (m_waiting.size() > maxWaiting || (m_waitingBytes > maxWaitingBytes && m_waiting.size() > 1))
        dropOldest();
    saveNext();
}

void Recording::dropOldest()
{
    noteLost(m_waiting.front().id);
    settleFirst();
    ++m_report.lost;
    emit changed();
}

void Recording::presentEntry(QObject* context, std::function<void(const Present&)> answer)
{
    if (state() != State::On || !m_connection || !m_canAnswer) {
        answer({});
        return;
    }
    const quint64 number = ++m_lastQuestion;
    m_questions.push_back({number, context, std::move(answer), {}});
    m_connection->send(AreYouCurrent{number});
    QTimer::singleShot(m_settings.answerMs, this, [this, number] {
        this->answer([number](const Question& question) { return question.number == number; }, {});
    });
}

void Recording::take(const Current& current)
{
    const auto isMeant = [&](const Question& question) { return question.number == current.number; };
    const auto question = std::ranges::find_if(m_questions, isMeant);
    if (question == m_questions.end())
        return; // too late
    const auto copy = std::ranges::find_if(m_taken, [&](const Taken& taken) {
        return current.copy != 0 && taken.pid == m_pid && taken.number == current.copy;
    });
    if (copy != m_taken.end() && !copy->entry)
        question->id = copy->id; // answered when it is saved
    else
        answer(isMeant, {copy == m_taken.end() ? std::nullopt : copy->entry, current.isRefillUnread});
}

void Recording::answer(const std::function<bool(const Question&)>& isMeant, const Present& present)
{
    QList<Question> meant;
    for (qsizetype i = 0; i < m_questions.size();) {
        if (isMeant(m_questions[i]))
            meant << m_questions.takeAt(i);
        else
            ++i;
    }
    for (const Question& question : std::as_const(meant)) { // which may ask something new
        if (question.context)
            question.answer(present);
    }
}

void Recording::noteSaved(quint64 id, qint64 entry)
{
    for (Taken& taken : m_taken) {
        if (taken.id == id)
            taken.entry = entry;
    }
    answer([id](const Question& question) { return question.id == id; }, {entry});
}

void Recording::noteLost(quint64 id)
{
    std::erase_if(m_taken, [id](const Taken& taken) { return taken.id == id && !taken.entry; });
    answer([id](const Question& question) { return question.id == id; }, {});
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
    m_isForgotten = false;
    const Waiting& first = m_waiting.front();
    m_savingId = first.id;
    if (!first.onlyIfNew) {
        save(first);
        return;
    }
    m_service.newest(this, [this, first](const Result<std::optional<Entry>>& newest) {
        if (m_isForgotten) {
            savingForgotten();
            return;
        }
        if (!newest) {
            savingDone(first.id, newest.error());
            return;
        }
        const std::optional<Entry>& entry = newest.value();
        if (entry && identityOf(entry->formats, entry->files, entry->summary.imageSize)
                         .isSameAs(identityOf(first.entry.formats, first.entry.files, first.entry.imageSize))) {
            noteSaved(first.id, entry->summary.id);
            savingDone(first.id, StoreError::NothingToSave);
        } else {
            save(first);
        }
    });
}

void Recording::save(const Waiting& copy)
{
    m_service.add(copy.entry, this, [this, id = copy.id](const Result<qint64>& result) { savingDone(id, result); });
}

void Recording::savingForgotten()
{
    m_isSaving = false;
    noteLost(m_savingId);
    if (!m_waiting.empty() && m_waiting.front().id == m_savingId)
        settleFirst();
    forgetTrouble();
    saveNext();
}

void Recording::savingDone(quint64 id, const Result<qint64>& result)
{
    // Had it been saved, the clearing would have found it.
    if (m_isForgotten && !result && result.error() != StoreError::NothingToSave) {
        if (result.error() == StoreError::Damaged)
            setTrouble(StoreError::Damaged);
        savingForgotten();
        return;
    }
    m_isSaving = false;
    // Too many others may have pushed it out meanwhile.
    const bool isWaiting = !m_waiting.empty() && m_waiting.front().id == id;
    if (result || result.error() == StoreError::NothingToSave) {
        if (result)
            noteSaved(id, result.value());
        else
            noteLost(id);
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
            noteLost(id);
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
