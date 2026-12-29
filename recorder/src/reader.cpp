#include "reader.hpp"
#include "format_names.hpp"
#include "process.hpp"

#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QImageReader>
#include <QStringDecoder>
#include <QTextDocumentFragment>

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <map>
#include <mutex>
#include <thread>

#include <sys/stat.h>

namespace clip::recorder {

using namespace handover;

namespace {

constexpr qsizetype htmlForText = 1024 * 1024;
constexpr qsizetype filesWithDetails = 1'000;
constexpr qsizetype maxFiles = 500'000; // many more would not fit into one message to clip
constexpr qint64 megabyte = 1024 * 1024;
constexpr std::size_t maxSkipped = 20;

QByteArray kindOf(const QByteArray& name)
{
    return name.split(';').constFirst().trimmed().toLower();
}

QByteArray fingerprintOf(const QList<QByteArray>& names)
{
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for (const QByteArray& name : names) {
        hash.addData(name);
        hash.addData("\n");
    }
    return hash.result();
}

QByteArray hashOf(const QByteArray& text) { return QCryptographicHash::hash(text, QCryptographicHash::Sha256); }

// The positions of the formats to take, -1 if there is none.
struct Choice {
    qsizetype plainText = -1;
    qsizetype files = -1;
    qsizetype picture = -1;
    qsizetype html = -1;
    QList<qsizetype> otherFormatting;
};

qsizetype plainTextIn(const QList<QByteArray>& names)
{
    qsizetype withoutEncoding = -1;
    qsizetype other = -1;
    for (qsizetype i = 0; i < names.size(); ++i) {
        const QByteArray name = names[i].toLower().replace(' ', "");
        if (name == "text/plain;charset=utf-8")
            return i;
        if (name == "text/plain" && withoutEncoding < 0)
            withoutEncoding = i;
        if (kindOf(name) == "text/plain" && other < 0 && (!name.contains("charset=") || name.contains("charset=utf-8")))
            other = i;
    }
    return withoutEncoding >= 0 ? withoutEncoding : other;
}

Choice choiceFrom(const QList<QByteArray>& names)
{
    const auto first = [&](const auto& condition) {
        const auto found = std::ranges::find_if(names, condition);
        return found == names.end() ? qsizetype(-1) : found - names.begin();
    };
    const auto ofKind = [&](const char* kind) { return first([&](const QByteArray& name) { return kindOf(name) == kind; }); };
    Choice choice;
    choice.plainText = plainTextIn(names);
    choice.files = ofKind("text/uri-list");
    if (choice.files < 0)
        choice.files = ofKind("x-special/gnome-copied-files");
    choice.picture = ofKind("image/png");
    if (choice.picture < 0)
        choice.picture = first([](const QByteArray& name) { return kindOf(name).startsWith("image/") && kindOf(name) != "image/x-qt-image"; });
    choice.html = ofKind("text/html");
    for (qsizetype i = 0; i < names.size(); ++i) {
        for (const char* kind : {"text/rtf", "text/richtext", "application/rtf", "application/x-openoffice-embed-source-xml",
                                 "application/x-openoffice-objectdescriptor-xml"}) {
            if (kindOf(names[i]) == kind)
                choice.otherFormatting << i;
        }
    }
    return choice;
}

bool isBlank(const QString& text)
{
    return std::ranges::all_of(text, [](QChar letter) { return letter.isSpace(); });
}

bool isBlankText(const QByteArray& text)
{
    // Almost every text shows it at its beginning.
    const auto beginning = QString::fromUtf8(text.left(1'000));
    if (!std::ranges::all_of(beginning, [](QChar letter) { return letter.isSpace() || letter == QChar::ReplacementCharacter; }))
        return false;
    return isBlank(QString::fromUtf8(text));
}

QString textOf(const QByteArray& html)
{
    const QByteArray beginning = html.left(htmlForText);
    auto decoder = QStringDecoder::decoderForHtml(beginning);
    QString decoded = decoder(beginning);
    while (decoded.endsWith(QChar(u'\0'))) // LibreOffice marks the end with one
        decoded.chop(1);
    return QTextDocumentFragment::fromHtml(decoded).toPlainText();
}

QByteArrayList addressesIn(const QByteArray& list, bool isGnomes)
{
    QByteArrayList addresses;
    for (const QByteArray& line : list.split('\n')) {
        const QByteArray address = line.trimmed();
        if (!address.isEmpty() && !address.startsWith('#'))
            addresses << address;
    }
    if (isGnomes && !addresses.isEmpty())
        addresses.removeFirst(); // "copy" or "cut"
    return addresses;
}

FoundProgram programOf(const Change& change, FirstReport first)
{
    return change.findProgram ? change.findProgram(first) : FoundProgram{change.program, change.possible};
}

QStringList idsOf(const FoundProgram& found)
{
    QStringList ids = found.possible;
    if (found.program && !ids.contains(found.program->id))
        ids << found.program->id;
    return ids;
}

FileDetails lookUpFile(const QByteArray& uri)
{
    FileDetails file{uri, {}, {}, {}};
    QByteArray path = uri.sliced(qstrlen("file://"));
    if (path.startsWith("localhost/"))
        path = path.sliced(qstrlen("localhost"));
    std::this_thread::sleep_for(std::chrono::milliseconds(timeFor("lookup", 0)));
    struct stat info {};
    if (!path.startsWith('/') || ::stat(QByteArray::fromPercentEncoding(path).constData(), &info) != 0)
        return file;
    file.isFolder = S_ISDIR(info.st_mode);
    if (!*file.isFolder)
        file.size = info.st_size;
    file.modifiedMs = info.st_mtim.tv_sec * 1'000 + info.st_mtim.tv_nsec / 1'000'000;
    return file;
}

} // namespace

Reader::Reader(ClipboardSource& source, ReadingListener& listener, const Limits& limits, FileLookup lookUp)
    : m_source(source), m_listener(listener), m_limits(limits), m_lookUp(lookUp ? std::move(lookUp) : &lookUpFile)
{
    m_source.setListener([this](const Change& change) { takeChange(change); });
    m_loopQuiet.setSingleShot(true);
    connect(&m_loopQuiet, &QTimer::timeout, this, &Reader::takeWaiting);
    m_loopEnd.setSingleShot(true);
    connect(&m_loopEnd, &QTimer::timeout, this, [this] { m_isLoop = false; });
}

void Reader::setRules(const Rules& rules)
{
    const std::scoped_lock lock(m_rulesMutex);
    const bool hasGrown = m_rules && std::ranges::any_of(rules.excluded, [&](const QString& id) {
        return !m_rules->excluded.contains(id, Qt::CaseInsensitive);
    });
    m_areRefillsRead = rules.areRefillsRead && !m_areRefillsOver && (!m_rules || m_areRefillsRead);
    if (hasGrown) { // the program may have copied before
        ++m_additions;
        keepRefillsOut();
    }
    m_rules = rules;
    m_rules->maxBytes = std::clamp(rules.maxBytes, megabyte, 64 * megabyte);
}

bool Reader::hasExclusions()
{
    const std::scoped_lock lock(m_rulesMutex);
    return m_rules && !m_rules->excluded.isEmpty();
}

bool Reader::isExcluded(const FoundProgram& found)
{
    const std::scoped_lock lock(m_rulesMutex);
    const QStringList ids = idsOf(found);
    const auto id = std::ranges::find_if(ids, [&](const QString& id) { return m_rules && m_rules->excluded.contains(id, Qt::CaseInsensitive); });
    if (id == ids.end())
        return false;
    keepRefillsOut();
    if (timeFor("sources", 0) != 0) // for checks in real sessions
        std::fprintf(stderr, "clip-recorder: kept out: program %s\n", qUtf8Printable(*id));
    return true;
}

void Reader::keepRefillsOut()
{
    m_areRefillsRead = false;
    if (!std::exchange(m_areRefillsOver, true))
        forbidRefills();
}

void Reader::skip(const Change& change)
{
    if (!change.refill && !change.present && m_skipped.size() <= maxSkipped)
        m_skipped.push_back(change);
}

void Reader::judgeSkipped()
{
    const std::vector<Change> skipped = std::exchange(m_skipped, {});
    if (skipped.empty() || !hasExclusions())
        return;
    if (skipped.size() > maxSkipped) { // too many to ask for each
        const std::scoped_lock lock(m_rulesMutex);
        keepRefillsOut();
        return;
    }
    for (const Change& change : skipped) {
        if (isExcluded(programOf(change, FirstReport::NotAwaited)))
            return;
    }
}

bool Reader::isNextKeptOut()
{
    QCoreApplication::sendPostedEvents(); // the source reports a change only after the handling of the display's events
    if (m_isPaused)
        return true;
    if (!hasExclusions())
        return false;
    const auto isKeptOut = [this](const Change& change) { return isExcluded(programOf(change, FirstReport::NotAwaited)); };
    return m_skipped.size() > maxSkipped || std::ranges::any_of(m_skipped, isKeptOut) || (m_waiting && isKeptOut(m_waiting->change));
}

void Reader::begin(const Welcome& known)
{
    m_hasBegun = true;
    const std::optional<Early> early = std::exchange(m_early, {});
    const int missed = std::exchange(m_earlyCopies, 0) - (early && early->isCopy ? 1 : 0);
    m_known = known;
    if (known.paused)
        m_isPaused = true;
    if (known.isLogin)
        m_login.emplace(m_limits.loginMs);
    if (m_isPaused) {
        if ((early && early->isCopy) || !m_skipped.empty()) {
            const std::scoped_lock lock(m_rulesMutex);
            keepRefillsOut();
        }
        m_skipped.clear();
        return;
    }
    judgeSkipped();
    if (!known.isLogin) { // then the first change is the desktop's
        for (int i = 0; i < missed; ++i)
            m_listener.problem(ProblemKind::TooEarly);
    }
    if (early)
        readNow(early->change, early->copiedAt, &known);
    else
        readNow({}, QDateTime::currentDateTimeUtc(), &known);
}

void Reader::noteEarly(const Change& change)
{
    if (m_early && m_early->isCopy)
        skip(m_early->change);
    m_early.reset();
    if (change.emptied)
        return;
    const QList<QByteArray> names = m_source.offer().names;
    const bool isCopy = !change.refill && !change.present && !names.contains(refillMark) && !names.contains(ownMark) && !names.contains(selectionMark);
    m_early = Early{change, QDateTime::currentDateTimeUtc(), isCopy};
    if (isCopy)
        m_earlyCopies += change.changes;
}

void Reader::setPaused(bool on)
{
    if (m_isPaused.exchange(on) && !on) { // in the thread of this object; what came meanwhile stays out also when it is told anew
        m_known = {};
        m_known.keptOut = true;
    }
}

void Reader::askCurrent(std::function<void(const PresentCopy&)> answer)
{
    if (!m_hasBegun) {
        answer({});
        return;
    }
    m_questions.push_back(std::move(answer));
    answerQuestions();
}

void Reader::answerLater()
{
    if (!m_questions.empty())
        QMetaObject::invokeMethod(this, &Reader::answerQuestions, Qt::QueuedConnection);
}

void Reader::answerQuestions()
{
    // A reading that runs or waits ends with a call of answerLater().
    if (m_isAnswering || m_isReading || m_waiting || m_questions.empty())
        return;
    const std::size_t asked = m_questions.size(); // others may come now, and for them it would be too early
    m_isAnswering = true;
    m_source.catchUp();
    QCoreApplication::processEvents(); // hands the changes to this object
    m_isAnswering = false;
    if (m_isReading || m_waiting)
        return;
    compareRefill();
    if (m_waiting) {
        QMetaObject::invokeMethod(this, &Reader::takeWaiting, Qt::QueuedConnection);
        return;
    }
    for (std::size_t i = 0; i < asked; ++i) {
        const auto answer = std::move(m_questions.front());
        m_questions.pop_front();
        answer({m_current, m_isRefillUnread});
    }
    answerLater();
}

// A refill is kept out unread. But the function that pastes the present copy has to know whether it is the copy from before.
void Reader::compareRefill()
{
    if (m_refilled == 0)
        return;
    // The desktop does not tell whose it is: Klipper's can be of an excluded program, and any of one excluded since the copy.
    if ((m_refillNames.contains(refillMark) && !m_areRefillsRead) || m_plainAdditions != m_additions) {
        m_refilled = 0;
        m_isRefillUnread = true;
        return;
    }
    m_isReading = true; // a change that comes now waits
    m_source.readingBegins();
    const bool isSame = isSameText(m_refillNames);
    m_source.readingEnds();
    m_isReading = false;
    if (const quint64 refilled = std::exchange(m_refilled, 0); isSame)
        m_current = refilled; // 0 after a change
}

void Reader::takeChange(const Change& change)
{
    ++m_changes;
    m_isRefillUnread = false;
    const quint64 refilled = std::exchange(m_refilled, 0);
    const quint64 before = std::max(std::exchange(m_current, 0), refilled); // one of them is 0
    if (!m_hasBegun) {
        noteEarly(change);
        return;
    }
    if (change.emptied) {
        if (before != 0) // else it may be told twice
            m_beforeEmptied = before;
        return;
    }
    // Only a refill right after it can bring the copy back.
    if (m_isPaused || m_waiting || change.changes != 1)
        m_beforeEmptied = 0;
    if (m_isPaused) {
        m_hasFailed = false;
        if (!change.refill && !change.present) { // Klipper keeps what is copied now
            const std::scoped_lock lock(m_rulesMutex);
            keepRefillsOut();
        }
        return;
    }
    const bool isInLoop = !change.present && isLoop(change);
    if (isInLoop && m_wasReadInLoop && (m_isReading || m_sinceReading.elapsed() < m_limits.quietMs)) {
        // The reading has caused it, and the next one would cause another.
        m_hasFailed = false;
        m_beforeEmptied = 0;
        m_loopEnd.start(m_limits.loopEndMs);
        skip(change);
        return;
    }
    // One that waits is over with this one.
    if (m_waiting)
        skip(m_waiting->change);
    const int missed = m_waiting ? m_waiting->change.changes : 0;
    m_waiting = Waiting{change, QDateTime::currentDateTimeUtc()};
    m_waiting->change.changes += missed;
    if (isInLoop)
        m_loopQuiet.start(m_limits.quietMs);
    else
        takeWaiting();
}

void Reader::takeWaiting()
{
    if (m_isPaused && m_waiting) {
        const std::scoped_lock lock(m_rulesMutex);
        keepRefillsOut(); // it is not looked at any more
        m_waiting.reset();
        m_hasFailed = false;
    }
    if (!m_waiting || m_isReading || m_loopQuiet.isActive()) {
        if (!m_waiting)
            answerLater();
        return;
    }
    const Waiting next = *std::exchange(m_waiting, {});
    judgeSkipped();
    const Welcome known = m_known;
    readNow(next.change, next.copiedAt, next.change.present ? &known : nullptr);
}

void Reader::readNow(const Change& change, const QDateTime& copiedAt, const Welcome* known)
{
    m_wasReadInLoop = m_isLoop;
    m_isReading = true;
    m_changesBefore = m_changes;
    m_source.readingBegins();
    read(change, copiedAt, known);
    m_source.readingEnds();
    m_isReading = false;
    m_sinceReading.start();
    if (m_waiting)
        QMetaObject::invokeMethod(this, &Reader::takeWaiting, Qt::QueuedConnection);
    else
        answerLater();
}

bool Reader::isLoop(const Change& change)
{
    m_lastSecond.emplace_back(QDeadlineTimer(1'000), change.changes);
    int changes = 0;
    while (m_lastSecond.front().first.hasExpired())
        m_lastSecond.pop_front();
    for (const auto& [until, count] : m_lastSecond)
        changes += count;
    if (changes > m_limits.changes && !std::exchange(m_isLoop, true)) {
        m_listener.problem(ProblemKind::Loop);
        m_loopEnd.start(m_limits.loopEndMs);
    }
    return m_isLoop;
}

bool Reader::isReadable(const QList<QByteArray>& names, QDeadlineTimer deadline)
{
    if (!names.contains(passwordMark))
        return true;
    const Content mark = m_source.read(passwordMark, 1'000, deadline);
    return mark.outcome == Outcome::Complete && mark.data.trimmed().replace('\0', "") != "secret";
}

bool Reader::isFromLastSession(const Change& change, bool isPresent)
{
    const std::optional<QDeadlineTimer> login = std::exchange(m_login, {});
    // With more than one change this content is a later one.
    return login && (isPresent || (!login->hasExpired() && change.changes == 1));
}

// Whether the desktop has put back the copy that was read last. Its own history does not keep every copy, and then an
// earlier one comes.
bool Reader::isSameText(const QList<QByteArray>& names)
{
    const qsizetype position = choiceFrom(names).plainText;
    if (m_plainSize < 0 || position < 0)
        return false;
    const Content text = m_source.read(names[position], m_plainSize, QDeadlineTimer(1'000));
    return text.outcome == Outcome::Complete && text.data.size() == m_plainSize && hashOf(text.data) == m_plainText;
}

void Reader::end(ReadingResult result, const std::optional<NewEntry>& entry, bool onlyIfNew)
{
    const ReadingListener::Ended ended = m_listener.readingEnds(result, entry, onlyIfNew);
    m_known.keptOut = ended.isKeptOut || result == ReadingResult::KeptOut || result == ReadingResult::NotACopy;
    m_known.tries = result == ReadingResult::Failed ? 2 : 0; // not again
    if (m_changes == m_changesBefore)
        m_current = ended.copy;
}

void Reader::read(const Change& change, const QDateTime& copiedAt, const Welcome* known)
{
    const bool onlyIfNew = known != nullptr;
    const quint64 beforeEmptied = std::exchange(m_beforeEmptied, 0);
    const Offer offer = m_source.offer();
    if (!offer.names.isEmpty() && isFromLastSession(change, onlyIfNew)) {
        m_hasFailed = false;
        m_known.fingerprint = fingerprintOf(offer.names);
        m_listener.readingBegins(m_known.fingerprint, Stage::Mark, QDeadlineTimer(m_limits.readingMs), onlyIfNew);
        end(ReadingResult::KeptOut, {}, onlyIfNew);
        return;
    }
    const bool isKlippers = offer.names.contains(refillMark);
    const bool isRefill = change.refill || isKlippers;
    if (isRefill && (!m_hasFailed || change.changes != 1 || onlyIfNew || (isKlippers && !m_areRefillsRead))) {
        m_hasFailed = false;
        m_known.fingerprint = fingerprintOf(offer.names);
        m_known.keptOut = true;
        if (m_changes == m_changesBefore)
            m_isRefillUnread = isKlippers && !m_areRefillsRead;
        if (change.changes == 1 && m_changes == m_changesBefore) {
            m_refilled = beforeEmptied;
            m_refillNames = offer.names;
        }
        return;
    }
    m_hasFailed = false;
    const auto findProgram = [&](FirstReport first) {
        if (isRefill) // the desktop made it, while another window may have been active
            return m_failedProgram;
        return programOf(change, first);
    };
    if (offer.outcome != Outcome::Complete) {
        if (hasExclusions() && isExcluded(findProgram(FirstReport::Awaited))) {
            m_known.fingerprint.clear();
            m_listener.readingBegins({}, Stage::Mark, QDeadlineTimer(m_limits.readingMs), onlyIfNew);
            end(ReadingResult::KeptOut, {}, onlyIfNew);
            return;
        }
        m_listener.problem(ProblemKind::NoAnswer);
        return;
    }
    const QList<QByteArray>& names = offer.names;
    if (names.isEmpty())
        return;
    const QByteArray fingerprint = fingerprintOf(names);
    int limitMs = m_limits.readingMs;
    if (known) {
        const bool isSame = known->fingerprint == fingerprint;
        if ((known->keptOut && (isSame || known->fingerprint.isEmpty())) || (isSame && known->tries > 1))
            return;
        if (isSame && known->tries == 1)
            limitMs = m_limits.retryMs;
    }
    m_known.fingerprint = fingerprint;
    const QDeadlineTimer deadline(limitMs);
    m_listener.readingBegins(fingerprint, Stage::Mark, deadline, onlyIfNew);
    if (names.contains(ownMark) || names.contains(selectionMark)) {
        end(ReadingResult::NotACopy, {}, onlyIfNew);
        return;
    }
    // Before anything is requested, even the password mark. If nothing is excluded, reading does not wait for this.
    std::optional<FoundProgram> found;
    if (hasExclusions()) {
        found = findProgram(FirstReport::Awaited);
        m_listener.programsKnown(idsOf(*found));
        if (isExcluded(*found)) {
            end(ReadingResult::KeptOut, {}, onlyIfNew);
            return;
        }
    }
    if (!isReadable(names, deadline)) {
        end(ReadingResult::KeptOut, {}, onlyIfNew);
        return;
    }
    m_listener.readingBegins(fingerprint, Stage::Content, deadline, onlyIfNew);
    const qint64 maxBytes = [&] {
        const std::scoped_lock lock(m_rulesMutex);
        return std::min(m_limits.bytes, m_rules ? m_rules->maxBytes : m_limits.bytes);
    }();
    m_plainSize = -1;
    m_plainAdditions = m_additions;

    std::map<qsizetype, QByteArray> taken; // by position, so in the offered order
    QByteArray madeText; // from the HTML
    NewEntry entry;
    // At most once, and only when the program that copied may close: finding its name can take a moment.
    const auto nameProgram = [&] {
        if (!found) {
            found = findProgram(FirstReport::NotAwaited);
            m_listener.programsKnown(idsOf(*found));
        }
        entry.program = found->program;
    };
    entry.copiedAtMs = copiedAt.toMSecsSinceEpoch();
    qint64 left = maxBytes;
    bool hasAnswer = true;
    bool hasEmptyAnswer = false; // the others may still have something
    bool isTooLarge = false;
    // Whether the format has been read.
    const auto take = [&](qsizetype position) {
        if (position < 0 || !hasAnswer)
            return false;
        Content content = m_source.read(names[position], left, deadline);
        if (content.outcome == Outcome::Complete && content.mayBeNext && isNextKeptOut())
            content = {Outcome::Gone, {}};
        if (content.outcome == Outcome::TooLarge)
            isTooLarge = true;
        else if (content.outcome == Outcome::Empty)
            hasEmptyAnswer = true;
        else if (content.outcome != Outcome::Complete)
            hasAnswer = false;
        if (content.outcome != Outcome::Complete)
            return false;
        left -= content.data.size();
        taken[position] = std::move(content.data);
        return true;
    };
    const auto soFar = [&] {
        entry.formats.clear();
        for (const auto& [position, data] : taken)
            entry.formats << Format{names[position], data};
        if (!madeText.isEmpty())
            entry.formats << Format{"text/plain;charset=utf-8", madeText};
        return entry;
    };
    const auto finish = [&](ReadingResult result) {
        end(result, result == ReadingResult::Taken ? std::optional(soFar()) : std::nullopt, onlyIfNew);
    };

    // First what makes the copy: the plain text, the file list or the picture.
    const Choice choice = choiceFrom(names);
    bool hasPlainText = take(choice.plainText);
    bool isBlankOffered = false;
    if (hasPlainText && isBlankText(taken[choice.plainText])) {
        taken.erase(choice.plainText); // counts as none
        hasPlainText = false;
        isBlankOffered = true;
    }
    if (hasPlainText) {
        m_plainText = hashOf(taken[choice.plainText]);
        m_plainSize = taken[choice.plainText].size();
        m_listener.readSoFar(soFar());
    }
    if (take(choice.files)) {
        const QByteArrayList addresses =
            addressesIn(taken[choice.files], kindOf(names[choice.files]) == "x-special/gnome-copied-files");
        taken.erase(choice.files); // the addresses are the content
        isTooLarge = isTooLarge || addresses.size() > maxFiles;
        const bool isOnlyWeb = std::ranges::all_of(addresses, [](const QByteArray& address) {
            const QByteArray scheme = address.left(address.indexOf(':')).toLower();
            return scheme == "http" || scheme == "https" || scheme == "ftp" || scheme == "mailto";
        });
        if (!isTooLarge && (!hasPlainText || !isOnlyWeb))
            entry.files = detailsOf(addresses);
    }
    bool hasPicture = false;
    if (!hasPlainText && !isTooLarge && take(choice.picture)) {
        hasPicture = true;
        QBuffer buffer(&taken[choice.picture]);
        const QSize size = QImageReader(&buffer).size();
        if (size.isValid())
            entry.imageSize = size;
    }
    if (isTooLarge) {
        m_listener.problem(ProblemKind::TooLarge);
        finish(ReadingResult::Nothing);
        return;
    }
    const bool isMade = hasPlainText || !entry.files.isEmpty() || hasPicture;
    if (isMade) {
        nameProgram();
        m_listener.readSoFar(soFar());
    }

    // Then its formatting.
    const bool hasHtml = take(choice.html);
    for (const qsizetype position : choice.otherFormatting)
        take(position);
    // If all of them are empty, the program has probably closed.
    if (!isMade && (!hasAnswer || (hasEmptyAnswer && taken.empty() && !isBlankOffered && !isTooLarge))) {
        m_hasFailed = !onlyIfNew && !names.contains(passwordMark);
        if (m_hasFailed) {
            nameProgram();
            m_failedProgram = *found;
        }
        m_listener.problem(ProblemKind::NoAnswer);
        finish(ReadingResult::Failed);
        return;
    }
    if (isTooLarge)
        m_listener.problem(taken.empty() && !isMade ? ProblemKind::TooLarge : ProblemKind::FormattingLeftOut);
    if (!isMade) {
        if (hasHtml) {
            m_listener.readSoFar(soFar()); // in case the next step takes too long
            QString text = textOf(taken[choice.html]);
            if (isBlank(text) && taken[choice.html].size() <= htmlForText)
                taken.clear();
            text.remove(QChar::ObjectReplacementCharacter); // stands for a picture
            if (!isBlank(text))
                madeText = text.toUtf8();
        } else if (isBlankOffered) {
            taken.clear();
        }
    }
    if (!isMade && taken.empty()) {
        finish(ReadingResult::Nothing);
        return;
    }
    nameProgram();
    finish(ReadingResult::Taken);
}

QList<FileDetails> Reader::detailsOf(const QByteArrayList& addresses) const
{
    QList<FileDetails> files;
    for (const QByteArray& address : addresses)
        files << FileDetails{address, {}, {}, {}};

    // A file system that does not answer keeps its thread for ever, so the thread owns everything it uses.
    struct Shared {
        std::mutex mutex;
        std::condition_variable changed;
        QList<FileDetails> files;
        bool isDone = false;
    };
    const auto shared = std::make_shared<Shared>();
    shared->files = files;
    std::thread([shared, addresses, lookUp = m_lookUp] {
        for (qsizetype i = 0; i < std::min(addresses.size(), filesWithDetails); ++i) {
            if (!addresses[i].startsWith("file://"))
                continue;
            const FileDetails file = lookUp(addresses[i]);
            const std::scoped_lock lock(shared->mutex);
            shared->files[i] = file;
        }
        const std::scoped_lock lock(shared->mutex);
        shared->isDone = true;
        shared->changed.notify_one();
    }).detach();
    std::unique_lock lock(shared->mutex);
    shared->changed.wait_for(lock, std::chrono::milliseconds(m_limits.fileDetailsMs), [&] { return shared->isDone; });
    return shared->files;
}

} // namespace clip::recorder
