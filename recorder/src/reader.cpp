#include "reader.hpp"
#include "format_names.hpp"

#include <QBuffer>
#include <QCryptographicHash>
#include <QImageReader>
#include <QStringDecoder>
#include <QTextDocumentFragment>

#include <algorithm>
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>

#include <sys/stat.h>

namespace clip::recorder {

using namespace handover;

namespace {

constexpr qsizetype htmlForText = 1024 * 1024;
constexpr qsizetype filesWithDetails = 1'000;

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
    return QTextDocumentFragment::fromHtml(decoder(beginning)).toPlainText();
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

FileDetails lookUpFile(const QByteArray& uri)
{
    FileDetails file{uri, {}, {}, {}};
    QByteArray path = uri.sliced(qstrlen("file://"));
    if (path.startsWith("localhost/"))
        path = path.sliced(qstrlen("localhost"));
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
    m_source.setListener([this](const Change& change) { takeChange(change, QDateTime::currentDateTimeUtc()); });
}

void Reader::begin(const Welcome& known)
{
    m_isPaused = known.paused;
    if (m_isPaused)
        return;
    m_isReading = true;
    read({}, QDateTime::currentDateTimeUtc(), true);
    m_isReading = false;
    if (m_waiting)
        QMetaObject::invokeMethod(this, &Reader::takeWaiting, Qt::QueuedConnection);
}

void Reader::setPaused(bool on)
{
    m_isPaused = on;
}

void Reader::takeChange(const Change& change, const QDateTime& copiedAt)
{
    if (m_isPaused) {
        m_hasFailed = false;
        return;
    }
    // One that waits is over with this one.
    const int missed = m_waiting ? std::exchange(m_waiting, {})->change.changes : 0;
    Waiting next{change, copiedAt};
    next.change.changes += missed;
    if (m_isReading) {
        m_waiting = next;
        return;
    }
    m_isReading = true;
    read(next.change, copiedAt, false);
    m_isReading = false;
    if (m_waiting)
        QMetaObject::invokeMethod(this, &Reader::takeWaiting, Qt::QueuedConnection);
}

void Reader::takeWaiting()
{
    if (!m_waiting || m_isReading)
        return;
    const Waiting next = *std::exchange(m_waiting, {});
    takeChange(next.change, next.copiedAt);
}

bool Reader::isReadable(const QList<QByteArray>& names, QDeadlineTimer deadline)
{
    if (names.contains(ownMark) || names.contains(selectionMark))
        return false;
    if (!names.contains(passwordMark))
        return true;
    const Content mark = m_source.read(passwordMark, 1'000, deadline);
    return mark.outcome == Outcome::Complete && mark.data.trimmed().replace('\0', "") != "secret";
}

void Reader::read(const Change& change, const QDateTime& copiedAt, bool onlyIfNew)
{
    const Offer offer = m_source.offer();
    const bool isRefill = change.refill || offer.names.contains(refillMark);
    if (isRefill && (!m_hasFailed || change.changes != 1 || onlyIfNew))
        return;
    m_hasFailed = false;
    if (offer.outcome != Outcome::Complete) {
        m_listener.problem(ProblemKind::NoAnswer);
        return;
    }
    const QList<QByteArray>& names = offer.names;
    if (names.isEmpty())
        return;
    const QDeadlineTimer deadline(m_limits.readingMs);
    const QByteArray fingerprint = fingerprintOf(names);
    m_listener.readingBegins(fingerprint, Stage::Mark, deadline);
    if (!isReadable(names, deadline)) {
        m_listener.readingEnds(ReadingResult::KeptOut, {}, onlyIfNew);
        return;
    }
    m_listener.readingBegins(fingerprint, Stage::Content, deadline);

    std::map<qsizetype, QByteArray> taken; // by position, so in the offered order
    QByteArray madeText; // from the HTML
    NewEntry entry;
    entry.program = change.program;
    entry.copiedAtMs = copiedAt.toMSecsSinceEpoch();
    qint64 left = m_limits.bytes;
    bool hasAnswer = true;
    bool isTooLarge = false;
    // Whether the format has been read.
    const auto take = [&](qsizetype position) {
        if (position < 0 || !hasAnswer)
            return false;
        Content content = m_source.read(names[position], left, deadline);
        if (content.outcome == Outcome::TooLarge)
            isTooLarge = true;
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
    const auto end = [&](ReadingResult result) {
        m_listener.readingEnds(result, result == ReadingResult::Taken ? std::optional(soFar()) : std::nullopt, onlyIfNew);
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
    if (hasPlainText)
        m_listener.readSoFar(soFar());
    if (take(choice.files)) {
        const QByteArrayList addresses =
            addressesIn(taken[choice.files], kindOf(names[choice.files]) == "x-special/gnome-copied-files");
        taken.erase(choice.files); // the addresses are the content
        const bool isOnlyWeb = std::ranges::all_of(addresses, [](const QByteArray& address) {
            const QByteArray scheme = address.left(address.indexOf(':')).toLower();
            return scheme == "http" || scheme == "https" || scheme == "ftp" || scheme == "mailto";
        });
        if (!hasPlainText || !isOnlyWeb)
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
        end(ReadingResult::Nothing);
        return;
    }
    const bool isMade = hasPlainText || !entry.files.isEmpty() || hasPicture;
    if (isMade)
        m_listener.readSoFar(soFar());

    // Then its formatting.
    const bool hasHtml = take(choice.html);
    for (const qsizetype position : choice.otherFormatting)
        take(position);
    if (!hasAnswer && !isMade) {
        m_hasFailed = !onlyIfNew && !names.contains(passwordMark);
        m_listener.problem(ProblemKind::NoAnswer);
        end(ReadingResult::Failed);
        return;
    }
    if (isTooLarge)
        m_listener.problem(taken.empty() && !isMade ? ProblemKind::TooLarge : ProblemKind::FormattingLeftOut);
    if (!isMade) {
        if (hasHtml) {
            m_listener.readSoFar(soFar()); // in case the next step takes too long
            QString text = textOf(taken[choice.html]);
            if (isBlank(text))
                taken.clear();
            text.remove(QChar::ObjectReplacementCharacter); // stands for a picture
            if (!isBlank(text))
                madeText = text.toUtf8();
        } else if (isBlankOffered) {
            taken.clear();
        }
    }
    if (!isMade && taken.empty()) {
        end(ReadingResult::Nothing);
        return;
    }
    end(ReadingResult::Taken);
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
