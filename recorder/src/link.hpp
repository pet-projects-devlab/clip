#pragma once

#include "process.hpp"
#include "reader.hpp"
#include "waiting_copies.hpp"

#include <QTimer>

#include <map>
#include <memory>
#include <mutex>

namespace clip::recorder {

// The recorder's connection to clip. It lives in a thread of its own, which never touches the clipboard, so it goes on
// when the reader is stuck: it keeps every copy until clip has saved it, and gives up a reading that does not end.
class Link : public QObject, public ReadingListener {
    Q_OBJECT
public:
    Link();
    ~Link() override;

    void start();

    // Hands over what waits, for at most this time, and then ends the program.
    void finish(int ms);

    // For the reader's thread.
    void setState(const handover::State& state);
    void readingBegins(const QByteArray& fingerprint, handover::Stage stage, QDeadlineTimer deadline, bool isPresent) override;
    void readSoFar(const NewEntry& entry) override;
    void programsKnown(const QStringList& ids) override;
    Ended readingEnds(handover::ReadingResult result, const std::optional<NewEntry>& entry, bool onlyIfNew) override;
    void problem(handover::ProblemKind kind) override;
    void answerCurrent(quint64 question, const PresentCopy& present);
    void setNaming(bool isWorking); // whether programs can be named. Only in this object's thread

signals:
    // What is not to be read. Comes before the next one and at every change. Take it at once, in this object's thread.
    void rulesChanged(const clip::handover::Rules& rules);
    // clip has answered for the first time, and has given its rules.
    void welcomed(const clip::handover::Welcome& known);
    // Nothing more is to be read, or it is again. Take it at once, in this object's thread.
    void pauseChanged(bool on);
    // clip wants to know which copy is on the clipboard now.
    void currentAsked(quint64 question);
    void finished();

private:
    void connectToClip();
    void startClip();
    void connected(std::unique_ptr<handover::Connection> connection);
    void disconnected();
    void take(const handover::Message& message);
    void send(const handover::Message& message);
    void sendEverything(); // that clip does not have, or may not have
    void watch();
    void endWhenDone();
    void end();
    std::unique_lock<std::mutex> lockUnlessGivenUp();
    quint64 keep(const NewEntry& entry, bool onlyIfNew); // its number; under the lock
    void count(handover::ProblemKind kind, int number); // under the lock

    // Of the link's thread.
    std::unique_ptr<handover::Connection> m_connection;
    bool m_isWelcomed = false;
    bool m_hasRules = false; // from this clip; an older one has none, and does not know everything that is said since then
    bool m_wasWelcomed = false;
    std::optional<bool> m_naming;
    bool m_isOver = false; // the end is intended
    std::optional<QDeadlineTimer> m_finish;
    QTimer m_reconnect;
    QTimer m_startClip; // runs while clip is away although it has not said goodbye
    QTimer m_alone; // runs until clip has been reached for the first time
    handover::RestartLimit m_restarts;
    QTimer m_watch;

    std::mutex m_mutex; // guards what follows
    struct Current {
        QDeadlineTimer deadline;
        qint64 memoryBefore = 0;
        bool isPresent = false; // it was there already at the start
        bool isReported = false; // that it cannot be read, by an earlier recorder
        std::optional<NewEntry> soFar;
        std::optional<QStringList> programs; // it can be from; nothing if that is not known yet
        bool areRulesNew = false; // others are excluded than at its beginning
        QList<handover::ProblemKind> problems; // told at its end
    };
    // Whether its program was excluded meanwhile, or that cannot be told; under the lock.
    bool isKeptOutNow() const;
    void noteWhileAway(bool isKeptOut); // for the next start; under the lock
    std::optional<Current> m_current;
    QStringList m_excluded;
    std::optional<QByteArray> m_login; // as clip has told it
    bool m_hasGivenUp = false;
    bool m_isClipAway = true;
    handover::Welcome m_known;
    std::optional<handover::State> m_state;
    std::optional<handover::Reading> m_lastReading;
    std::optional<handover::ReadingDone> m_lastDone;
    WaitingCopies m_copies;
    std::map<handover::ProblemKind, quint32> m_problems; // that clip has not heard of
    quint64 m_lastNumber = 0;
};

} // namespace clip::recorder
