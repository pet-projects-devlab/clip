#pragma once
#include "clipboard_source.hpp"
#include "handover.hpp"

#include <QDateTime>
#include <QElapsedTimer>
#include <QObject>
#include <QTimer>

#include <atomic>
#include <deque>
#include <mutex>
#include <vector>

namespace clip::recorder {

// Hears what the reader does. All calls come in the reader's thread.
class ReadingListener {
public:
    virtual ~ReadingListener() = default;
    // A reading begins, or goes on with its next stage. `isPresent`: the content was there already at the start.
    virtual void readingBegins(const QByteArray& fingerprint, handover::Stage stage, QDeadlineTimer deadline, bool isPresent) = 0;
    // What would be recorded if nothing more came.
    virtual void readSoFar(const NewEntry& entry) = 0;
    // The ids of all programs that the content can be from; once in a reading, before it is taken.
    virtual void programsKnown(const QStringList& ids) = 0;
    struct Ended {
        quint64 copy = 0; // the number of the copy that it has become, else 0
        bool isKeptOut = false; // its program was excluded meanwhile
    };
    // `entry` exists if something was taken.
    virtual Ended readingEnds(handover::ReadingResult result, const std::optional<NewEntry>& entry, bool onlyIfNew) = 0;
    virtual void problem(handover::ProblemKind kind) = 0;
};

// What is on the clipboard now.
struct PresentCopy {
    quint64 copy = 0; // its number; 0 if it is none, or if that is not certain
    bool isRefillUnread = false; // the desktop has put it back, and it must not be read to find out
};

struct Limits {
    qint64 bytes = 64 * 1024 * 1024; // of one copy
    int readingMs = 10'000;
    int retryMs = 3'000; // for a content whose first reading did not end
    int changes = 20;    // within a second; a program that makes more copies in a loop
    int quietMs = 200;
    int loopEndMs = 60'000;
    int fileDetailsMs = 500;
    int loginMs = 10'000; // in which the first content after a login is the desktop's
};

// Decides what is taken from an offered content.
class Reader : public QObject {
    Q_OBJECT
public:
    // What is known about a local file now; may block.
    using FileLookup = std::function<FileDetails(const QByteArray& uri)>;

    Reader(ClipboardSource& source, ReadingListener& listener, const Limits& limits = {}, FileLookup lookUp = {});

    // From any thread; counts at once.
    void setRules(const handover::Rules& rules);
    // Before this nothing is read, only watched; the rules have to be there. The content that is already there is read as far
    // as clip's knowledge of it allows. If the desktop tells it anew later, this object's own knowledge counts. Copies from
    // before that cannot be read any more are reported.
    void begin(const handover::Welcome& known);
    void setPaused(bool on); // from any thread

    // Tells which copy is on the clipboard now. While something is read the answer comes after it.
    void askCurrent(std::function<void(const PresentCopy&)> answer);

private:
    void takeChange(const Change& change);
    void noteEarly(const Change& change);
    void takeWaiting();
    void readNow(const Change& change, const QDateTime& copiedAt, const handover::Welcome* known);
    // `known` is what is known of a content that was there already; null for a change.
    void read(const Change& change, const QDateTime& copiedAt, const handover::Welcome* known);
    void end(handover::ReadingResult result, const std::optional<NewEntry>& entry, bool onlyIfNew);
    // Whether the desktop has put it back at the login. True at most once.
    bool isFromLastSession(const Change& change, bool isPresent);
    bool isLoop(const Change& change);
    void compareRefill();
    bool hasExclusions();
    // Whether one of these programs is excluded. Then refills are not read any more in this login.
    bool isExcluded(const FoundProgram& found);
    void keepRefillsOut(); // for the rest of the login; under m_rulesMutex
    // A copy that is over without having been read. Klipper can have kept it, so its program counts too.
    void skip(const Change& change);
    void judgeSkipped();
    // Whether the copy that came during this reading must not be read.
    bool isNextKeptOut();
    // What the password mark lets do: read everything, or nothing.
    bool isReadable(const QList<QByteArray>& names, QDeadlineTimer deadline);
    bool isSameText(const QList<QByteArray>& names);
    void answerQuestions();
    void answerLater(); // if somebody waits
    QList<FileDetails> detailsOf(const QByteArrayList& addresses) const;

    ClipboardSource& m_source;
    ReadingListener& m_listener;
    const Limits m_limits;
    const FileLookup m_lookUp;
    std::atomic<bool> m_isPaused = false;
    std::mutex m_rulesMutex;
    std::optional<handover::Rules> m_rules; // under it
    // Klipper does not keep every copy, so what it puts back can be an earlier one, and it does not tell whose.
    std::atomic<bool> m_areRefillsRead = false;
    bool m_areRefillsOver = false; // under it; no rules can bring them back
    std::atomic<int> m_additions = 0; // to the list
    std::vector<Change> m_skipped; // not judged yet
    bool m_hasBegun = false;
    struct Early {
        Change change;
        QDateTime copiedAt;
        bool isCopy = false;
    };
    std::optional<Early> m_early; // the last change before the beginning, unless its program has closed
    int m_earlyCopies = 0;
    handover::Welcome m_known; // of the last content: its names, whether it failed and whether it was kept out
    std::optional<QDeadlineTimer> m_login; // until the first content after a login has come
    // The last content that was no refill: whether it could not be read, without having a password mark. Only then a
    // refill has to replace it. Unknown contents count as no.
    bool m_hasFailed = false;
    FoundProgram m_failedProgram; // that copied it, for the refill
    std::deque<std::pair<QDeadlineTimer, int>> m_lastSecond; // changes, until when they count
    bool m_isLoop = false;
    bool m_wasReadInLoop = false; // the present or last content
    QTimer m_loopQuiet; // ends when the changes have stopped
    QTimer m_loopEnd;
    QElapsedTimer m_sinceReading; // since the end of the last one
    bool m_isReading = false;
    struct Waiting {
        Change change;
        QDateTime copiedAt;
    };
    std::optional<Waiting> m_waiting; // came while another content was read

    quint64 m_current = 0; // the copy that is on the clipboard
    quint64 m_refilled = 0; // the one that the desktop has probably put back; compared only when somebody asks
    QList<QByteArray> m_refillNames;
    bool m_isRefillUnread = false; // somebody has asked, but it must not be compared
    QByteArray m_plainText; // of the copy read last, as a hash
    qsizetype m_plainSize = -1; // -1: it has none
    int m_plainAdditions = 0; // m_additions when it was read
    quint64 m_beforeEmptied = 0; // the one before the last change, if that has emptied the clipboard
    quint64 m_changes = 0;
    quint64 m_changesBefore = 0; // the present or last reading
    std::deque<std::function<void(const PresentCopy&)>> m_questions;
    bool m_isAnswering = false;
};

} // namespace clip::recorder
