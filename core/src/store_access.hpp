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
                operation();
                return {};
            } else {
                return operation();
            }
        } catch (const SqliteError& error) {
            return storeError(error);
        } catch (StoreError error) {
            return error;
        }
    }

    // Reads entries as summaries; `rest` begins with WHERE, and `entry` is the entry's table there.
    template <class... Values>
    QList<EntrySummary> summaries(const QByteArray& rest, const Values&... values)
    {
        Statement rows = db.prepare((summaryQuery + rest).constData(), values...);
        return readSummaries(rows);
    }
    static const QByteArray summaryQuery;
    static QList<EntrySummary> readSummaries(Statement& rows);

    // Erases what is marked as deleted and overwrites its traces.
    void eraseDeleted();
    // Gives free pages back and empties the write-ahead log; false if another process reads the history.
    bool cleanUp();

    Database db;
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
