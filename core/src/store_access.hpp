#pragma once

#include "clip/history_store.hpp"
#include "database.hpp"
#include "schema.hpp"

#include <type_traits>

namespace clip {

inline const QString walSuffix = QStringLiteral("-wal");
inline const QString shmSuffix = QStringLiteral("-shm");
inline const QString journalSuffix = QStringLiteral("-journal"); // only while a history is created or leaves its log
inline const QString rewriteSuffix = QStringLiteral(".rewrite"); // the unfinished copy

StoreError systemError(); // from errno

// Moments of a rewrite that the tests look at.
enum class RewriteStep { Copied, Checked, Synced, LeavingLog, LogLeft, Closed, Renamed, Reopened };

struct HistoryStore::Private {
    Private(const QString& path, std::size_t version) : path(path), version(version) {}

    // Opens the connection with all its settings.
    void connect(bool isNew);
    // Opens an existing history again; one that is missing or empty is an error.
    void reconnect();

    // Runs an operation of the public interface and turns what it throws into a result.
    template <class Operation>
    auto perform(Operation operation) -> Result<std::invoke_result_t<Operation>>
    {
        try {
            if (!db.isOpen())
                reconnect();
            if constexpr (std::is_void_v<std::invoke_result_t<Operation>>) {
                withIndexRepair(operation);
                return {};
            } else {
                return withIndexRepair(operation);
            }
        } catch (const SqliteError& error) {
            return storeError(error);
        } catch (StoreError error) {
            return error;
        }
    }

    // The search index can be made again from the entries, so damage to it alone loses nothing: whatever meets
    // it, rebuild it and run the operation once more.
    template <class Operation>
    auto withIndexRepair(Operation operation)
    {
        try {
            return operation();
        } catch (const SqliteError& error) {
            if (!isIndexDamage(error))
                throw;
        }
        rebuildIndex();
        return operation();
    }
    bool isIndexDamage(const SqliteError& error);
    void rebuildIndex();
    static void refillIndex(Database& db); // the same without a transaction of its own
    // Whether the index still finds the oldest and the newest text. Damage can also look like an empty index,
    // which gives no error.
    bool indexAnswers();

    // Reads entries as summaries; `rest` begins with WHERE, and `entry` is the entry's table there.
    template <class... Values>
    QList<EntrySummary> summaries(const QByteArray& rest, const Values&... values)
    {
        Statement rows = db.prepare((summaryQuery + rest).constData(), values...);
        return readSummaries(rows);
    }
    static const QByteArray summaryQuery;
    static QList<EntrySummary> readSummaries(Statement& rows);

    // Deletes the entries of one deletion, and any that an earlier session left, with everything only they used.
    void eraseDeleted(qint64 deletion);
    // Gives free pages back and empties the write-ahead log, where erased data may still stand.
    // Reports Busy if another process still reads the history after the given time.
    void cleanUp(int waitMs);

    // Of all rules together, and of the size alone, which counts what the others remove.
    QList<EntryAt> outdated(const KeepRules& rules, qint64 nowMs);
    qint64 usedBytes(); // by what is neither deleted nor free

    bool isRewriteDue();
    void markRewriteDue();
    void rewrite(const std::stop_token& stop);
    void writeCopy(const QString& copy, const std::stop_token& stop);
    void checkCopy(const QString& copy, const std::stop_token& stop);
    void exchange(const QString& copy, qint64 othersBefore);
    static void removeUnfinishedCopy(const QString& path);
    void reached(RewriteStep step)
    {
        if (onRewriteStep)
            onRewriteStep(step);
    }

    const QString path;
    const std::size_t version; // of the schema
    std::function<void(RewriteStep)> onRewriteStep;
    Database db;
    static constexpr int busyWaitMs = 2'000;
    bool cleanUpPending = true;
    qint64 lastDeletion = 0;  // the highest number given so far
    qint64 endedDeletion = 0; // deletions up to this number are from earlier sessions and cannot be undone
};

// For the tests: reaches behind the public interface.
class StoreAccess {
public:
    static Result<HistoryStore::Opened> open(const QString& path, const SchemaSteps& steps)
    {
        return HistoryStore::open(path, steps);
    }
    static Database& database(HistoryStore& store) { return store.d->db; }
    static void onRewriteStep(HistoryStore& store, std::function<void(RewriteStep)> action)
    {
        store.d->onRewriteStep = std::move(action);
    }
};

} // namespace clip
