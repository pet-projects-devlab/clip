#pragma once

#include "clip/history_store.hpp"
#include "database.hpp"
#include "schema.hpp"

namespace clip {

struct HistoryStore::Private {
    explicit Private(const QString& path) : db(path, SQLITE_OPEN_READWRITE) {}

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
