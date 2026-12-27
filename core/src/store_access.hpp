#pragma once

#include "clip/history_store.hpp"
#include "database.hpp"
#include "schema.hpp"

#include <type_traits>

namespace clip {

struct HistoryStore::Private {
    explicit Private(const QString& path) : db(path, SQLITE_OPEN_READWRITE) {}

    // Runs an operation of the public interface and turns what it throws into a result.
    template <class Operation>
    auto perform(Operation operation) -> Result<std::invoke_result_t<Operation>>
    {
        try {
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
    void refillIndex(); // the same without a transaction of its own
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
};

} // namespace clip
