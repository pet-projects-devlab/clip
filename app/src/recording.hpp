#pragma once

#include "gnome_extension.hpp"
#include "handover.hpp"
#include "history_service.hpp"
#include "process.hpp"
#include "program_files.hpp"
#include "session_notes.hpp"

#include <QLocalServer>
#include <QPointer>
#include <QTimer>

#include <array>
#include <deque>
#include <functional>
#include <memory>

namespace clip::app {

// Takes the copies from clip-recorder and saves them. Whatever cannot be saved now stays in memory and is tried again.
class Recording : public QObject {
    Q_OBJECT
public:
    struct Settings {
        QString recorder;           // the program; empty means the one beside this program
        const ProgramFiles* files = nullptr; // knows the recorder of this version, also after an update
        QString platform;           // for it; empty means the one of this session
        bool isSessionStart = false; // on a desktop that puts back what the last session had on the clipboard
        bool isAfterUpdate = false; // then the recorder of the earlier version has ended already
        int adoptMs = handover::timeFor("adopt", 1'000);        // for a recorder that is still running
        int saveAgainMs = 5'000;
        int answerMs = 1'000; // for the question what is on the clipboard now
        int replaceMs = 120'000; // until a damaged history is replaced although the window is open
        GnomeExtension::Times extension;
        QDBusConnection bus = QDBusConnection::sessionBus();
    };

    // Copies that are not or not completely in the history.
    struct Report {
        int tooLarge = 0;
        int noAnswer = 0;
        int lost = 0; // too many were waiting
        int notSaved = 0;
        int withoutFormatting = 0;
        bool loop = false;
        bool operator==(const Report&) const = default;
    };

    Recording(HistoryService& service, std::function<bool()> isWindowVisible, Settings settings);
    ~Recording() override;

    // Call it before the history is opened.
    void start();

    // Nothing is read during a pause. It ends with the session.
    void setPaused(bool on);
    bool isPaused() const { return m_present.paused; }

    // The damaged file is kept. When a copy waits, this also happens by itself: at once if no window is visible, else
    // after a time or when the window is closed.
    void startNewHistory();
    void windowClosed();

    // Drops the copies of this time that are not saved yet, also those that are still on their way, and keeps the content of
    // the clipboard out if it belongs to them. What is being saved at this moment comes before everything the history is
    // asked for from now on.
    void forget(const HistoryStore::Range& range, qint64 nowMs);

    // The history is about to be replaced: nothing is asked of it until it has been opened again.
    void awaitHistory();

    // Reads no more, saves what waits for at most this time, and ends the recorder; then comes finished().
    void finish(int ms);
    // The same before another version takes over: what must not get into the history stays out there too.
    void handOver(int ms);
    // Whether a copy is being read or waits. A history that cannot be used without another version is no reason to wait.
    bool isAtWork() const;

    // Starting: GNOME's extension is not there yet, or not during a locked screen.
    enum class State { On, Paused, Starting, NotWorking, Unsupported };
    State state() const;

    // Why nothing can be saved at the moment.
    std::optional<StoreError> trouble() const { return m_trouble; }
    const Report& report() const { return m_report; }
    void dismissReport(); // all but the loop
    void dismissLoop();
    int waitingCopies() const { return static_cast<int>(m_waiting.size()); }
    // The recorder works, but the system has another Qt than the one that Clip was built for.
    bool doesNotFitQt() const { return m_doesNotFitQt; }
    qint64 recorderPid() const { return m_connection ? m_pid : 0; }
    // It has ended too often, and is not started any more.
    bool isRecorderGivenUp() const { return m_isGivenUp; }
    void startRecorderAgain();
    // On GNOME: why the extension does not work.
    std::optional<GnomeExtension::Reason> extensionTrouble() const { return m_extension.reason(); }
    void turnOnExtension() { m_extension.turnOn(); }

    // The entry that is on the clipboard now, if another program has copied it, it is saved and nobody has copied since;
    // else none, also in doubt. Answers within a second, perhaps at once, and not if the context has gone.
    void presentEntry(QObject* context, std::function<void(std::optional<qint64>)> answer);

signals:
    void changed(); // anything of the above
    void saved();
    void finished();
    // Everything the recorder says.
    void received(const clip::handover::Message& message);

private:
    // What is compared to find out whether a content is the one that was taken last.
    struct Identity {
        EntryType type = EntryType::Text;
        std::array<size_t, 2> content = {}; // of the text, the addresses, the picture or else the first format
        QByteArray format;                  // of the picture
        std::optional<QSize> imageSize;
        // The desktop may bring back a picture in another format. Then only the size can be compared.
        bool isSameAs(const Identity& other) const;
    };
    struct Waiting {
        quint64 id = 0; // here
        qint64 pid = 0; // of its recorder, and the number there
        quint64 number = 0;
        bool onlyIfNew = false;
        NewEntry entry;
        qint64 size = 0;
        int failures = 0;
    };

    // A copy of a recorder, and what has become of it.
    struct Taken {
        qint64 pid = 0;
        quint64 number = 0;
        quint64 id = 0; // here
        std::optional<qint64> entry; // once it is saved
    };
    struct Question {
        quint64 number = 0;
        QPointer<QObject> context;
        std::function<void(std::optional<qint64>)> answer;
        std::optional<quint64> id; // of the copy, which is not saved yet
    };

    static Identity identityOf(const QList<Format>& formats, const QList<FileDetails>& files, const std::optional<QSize>& imageSize);

    void historyOpened(const Result<Opening>& opening);
    void startRecorder();
    void connected();
    void disconnected();
    void recorderCrashed();
    void endWhenDone();
    void noteForNext();

    void tryFailed();

    void take(const handover::Message& message);
    void take(const handover::Hello& hello);
    void take(const handover::State& state);
    void take(const handover::Reading& reading);
    void take(const handover::ReadingDone& done);
    void take(const handover::Copy& copy);
    void take(const handover::Problem& problem);
    void take(const handover::Goodbye& goodbye);
    void take(const handover::Current& current);
    template <class T>
    void take(const T&) {} // means nothing here

    void saveNext();
    void save(const Waiting& copy);
    void savingForgotten();
    void forgetTrouble();
    void savingDone(quint64 id, const Result<qint64>& result);
    void settleFirst();
    void noteSaved(quint64 id, qint64 entry);
    void noteLost(quint64 id);
    void answer(const std::function<bool(const Question&)>& isMeant, std::optional<qint64> entry);
    void dropOldest();
    void setTrouble(std::optional<StoreError> trouble);

    HistoryService& m_service;
    const std::function<bool()> m_isWindowVisible;
    const Settings m_settings;
    const SessionNotes m_notes;
    GnomeExtension m_extension;

    QLocalServer m_server;
    std::unique_ptr<handover::Connection> m_connection;
    std::optional<handover::Farewell> m_farewell;
    QTimer m_start;  // of the recorder, a little later
    QTimer m_noHello;
    handover::RestartLimit m_restarts;
    bool m_isGivenUp = false;
    bool m_isAfterUpdate = false;
    bool m_isUnsupported = false;
    bool m_doesNotFitQt = false;
    QDeadlineTimer m_quiet{0}; // more copies may follow the last one
    bool m_isOutdated = false; // it has another version
    bool m_isForeign = false;  // even another file
    bool m_canAnswer = false;  // the one that is connected
    qint64 m_pid = 0;         // of the recorder that has reported last
    quint64 m_lastNumber = 0; // the highest one taken from it
    handover::Welcome m_present; // what a new recorder has to know about the content of the clipboard
    bool m_isLogin = false;      // until the first content after it has come
    int m_triesBefore = 0;       // of this content, by earlier recorders
    std::optional<handover::Stage> m_reading; // that has not ended

    std::deque<Waiting> m_waiting; // the oldest first
    qint64 m_waitingBytes = 0;
    quint64 m_lastId = 0;
    std::optional<Identity> m_lastTaken;
    quint64 m_lastTakenId = 0;
    std::deque<Taken> m_taken; // the last ones
    QList<Question> m_questions;
    quint64 m_lastQuestion = 0;
    qint64 m_lastTakenMs = 0; // when it was copied
    bool m_isLastTakenPicture = false;
    QList<std::pair<HistoryStore::Range, qint64>> m_forgotten; // times that were cleared, and when
    bool m_isOpen = false;
    bool m_isOpening = false; // asked for from here
    bool m_isSaving = false; // the first one
    quint64 m_savingId = 0;
    bool m_isForgotten = false; // it was cleared meanwhile
    QTimer m_again;
    QTimer m_replace; // the damaged history

    std::optional<QDeadlineTimer> m_finish;
    bool m_isOver = false;
    bool m_isHandingOver = false;

    std::optional<StoreError> m_trouble;
    Report m_report;
};

} // namespace clip::app
