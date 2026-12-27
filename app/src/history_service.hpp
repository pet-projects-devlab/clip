#pragma once

#include "clip/history_store.hpp"

#include <QObject>
#include <QPointer>
#include <QTimer>

#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>

class QThread;

namespace clip::app {

struct Opening {
    std::optional<QString> damagedFile; // where a damaged history was put aside
};

// Where the next page begins; a new one means the first page.
struct Cursor {
    bool started = false;
    bool pinnedDone = false;
    bool othersDone = false;
    std::optional<qint64> pinnedBefore;
    std::optional<qint64> othersBefore;
    int pinnedCount = 0;
};

struct ListPage {
    QList<EntrySummary> pinned; // up to 1,000, on the first page
    QList<EntrySummary> others; // up to 100; may be fewer although there are more
    std::optional<Cursor> next;
};

struct Counts {
    qint64 found = 0;
    qint64 total = 0;
    qint64 bytes = 0; // of the history on disk
};

struct News {
    static constexpr int size = 20; // of each group at most
    QList<EntrySummary> pinned;
    QList<EntrySummary> others;
    Counts counts;
};

// What a row in view shows beyond its summary.
struct RowSource {
    static constexpr int mostFiles = 200;
    QByteArray picture; // the first one, as it was offered
    QList<FileDetails> files;
};
QByteArray pictureOf(const Entry& entry);

// The only user of the history. Every call of the store runs in one thread of its own; the callbacks run in the
// thread of this object, in the order in which the store has done the work, and not at all once their context is gone.
class HistoryService : public QObject {
    Q_OBJECT
public:
    template <class T>
    using Callback = std::function<void(const Result<T>&)>;

    // Who wants something. Only what the user wants puts off the rewriting of the history.
    enum class Sender { User, Recorder };

    explicit HistoryService(QString path, QObject* parent = nullptr);
    // Finishes the waiting changes, drops everything else and waits for the running call.
    ~HistoryService() override;

    const QString& path() const { return m_path; }

    // The result also goes to everybody by the signal opened().
    void open(QObject* context, Callback<Opening> callback);
    void replaceDamaged(QObject* context, Callback<Opening> callback);

    // How the last opening ended; nothing before the first one.
    const std::optional<Result<Opening>>& lastOpening() const { return m_lastOpening; }

    // Without a cursor this drops all earlier lists, counts and news of the same context, also results that have not
    // been delivered yet. `downTo` reads on until the ordinary entries reach this position.
    void list(const Query& query, const Cursor& cursor, QObject* context, Callback<ListPage> callback,
              std::optional<qint64> downTo = {}, Sender sender = Sender::User);
    void count(const Query& query, QObject* context, Callback<Counts> callback, Sender sender = Sender::User);
    // The newest matching entries, for a list that is shown already.
    void news(const Query& query, QObject* context, Callback<News> callback);
    // Drops all earlier ones of the same context.
    void read(qint64 id, QObject* context, Callback<Entry> callback, Sender sender = Sender::User);

    // Behind everything the user waits for; like a recorded copy it does not put off a rewrite for long.
    void rowContents(qint64 id, QObject* context, Callback<RowSource> callback);

    // Drops all lists, counts, news and reads of a context.
    void drop(const QObject* context);

    // Not found if the history has been replaced by a new one meanwhile, whose numbers begin again.
    void copySource(qint64 id, QObject* context, Callback<Entry> callback);
    void setPinned(qint64 id, bool pinned, QObject* context, Callback<void> callback);
    void remove(const QList<qint64>& ids, QObject* context, Callback<qint64> callback);
    void restore(const QList<qint64>& deletions, QObject* context, Callback<int> callback);
    void erase(const QList<qint64>& deletions, QObject* context, Callback<void> callback);
    void programs(QObject* context, Callback<QList<Program>> callback);

    // For recorded copies. They stop a rewrite like everything else, but do not put it off for long.
    void add(const NewEntry& copy, QObject* context, Callback<qint64> callback);
    void newest(QObject* context, Callback<std::optional<Entry>> callback);

    // Whether a change or a copy is still on its way.
    bool hasWaitingChanges() const { return m_waitingChanges > 0; }

    // How long the user must want nothing before the history is rewritten, and how long after the last recorded copy a
    // rewrite that such a copy has stopped is tried again.
    void setIdleTime(int ms, int againMs = 5'000);

    // For tests: the next requests get this answer instead of the store's.
    void failNext(StoreError error, int count = 1) { m_nextFailures = QList<StoreError>(count, error); }

    // For tests: runs a function in the store's thread, after everything more important.
    void occupy(std::function<void(HistoryStore*)> action);

signals:
    void opened(const clip::Result<clip::app::Opening>& result);
    void changesDone();

private:
    enum class Lane { Change, Copy, Preview, Search, Other, Rows, Rewrite };
    struct Job {
        Lane lane;
        const QObject* context; // only compared
        std::function<void()> run;
    };

    template <class T, class Work>
    void ask(Lane lane, QObject* context, Callback<T> callback, Work work, Sender sender = Sender::User);
    template <class Work>
    void askToOpen(QObject* context, Callback<Opening> callback, Work work);
    void post(Lane lane, const QObject* context, std::function<void()> run);
    void dropWaiting(Lane lane, const QObject* context);
    quint64 generation(Lane lane, const QObject* context) const;
    void touch(Sender sender = Sender::User);
    void rewriteNow();
    void work();

    const QString m_path;
    QTimer m_idle;
    QTimer m_rewriteAgain;
    bool m_isTimeToRewrite = false; // the user has wanted nothing for long enough, and it is not done yet
    std::stop_source m_rewriteStop;
    int m_waitingChanges = 0;
    QList<StoreError> m_nextFailures;
    // Of Preview and Search, for each context: what was asked for in an earlier one is not delivered.
    std::map<std::pair<const QObject*, Lane>, quint64> m_generations;
    std::optional<Result<Opening>> m_lastOpening;
    quint64 m_newHistories = 0; // that everybody has been told of

    std::unique_ptr<HistoryStore> m_store; // used in the store's thread only
    quint64 m_newHistoriesMade = 0;        // this too

    std::mutex m_mutex; // guards what follows
    std::condition_variable m_wake;
    std::deque<Job> m_jobs;
    bool m_ending = false;

    std::unique_ptr<QThread> m_thread;
};

} // namespace clip::app
