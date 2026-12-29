#pragma once

#include "clip/history_store.hpp"
#include "database.hpp"
#include "schema.hpp"

#include <QFile>
#include <QSet>

#include <stop_token>
#include <type_traits>

#include <fcntl.h>
#include <unistd.h>

namespace clip {

inline const QString walSuffix = QStringLiteral("-wal");
inline const QString shmSuffix = QStringLiteral("-shm");
inline const QString journalSuffix = QStringLiteral("-journal"); // only while a history is created or leaves its log
inline const QString rewriteSuffix = QStringLiteral(".rewrite"); // the unfinished copy

StoreError systemError(); // from errno

// An open file or folder.
class Descriptor {
public:
    Descriptor(const QString& path, int flags, mode_t mode = 0)
        : m_descriptor(::open(QFile::encodeName(path).constData(), flags | O_CLOEXEC, mode))
    {
        if (m_descriptor < 0)
            throw systemError();
    }
    ~Descriptor() { ::close(m_descriptor); }
    Descriptor(const Descriptor&) = delete;
    Descriptor& operator=(const Descriptor&) = delete;

    void sync() const
    {
        if (::fsync(m_descriptor) != 0)
            throw systemError();
    }
    int number() const { return m_descriptor; }

private:
    int m_descriptor;
};

inline void throwIfStopped(const std::stop_token& stop)
{
    if (stop.stop_requested())
        throw StoreError::Interrupted;
}

// While it exists, a request to stop ends whatever the connection is doing.
class Stoppable {
public:
    Stoppable(Database& db, const std::stop_token& stop);
    ~Stoppable() { sqlite3_progress_handler(m_db.handle(), 0, nullptr, nullptr); }
    Stoppable(const Stoppable&) = delete;
    Stoppable& operator=(const Stoppable&) = delete;

private:
    Database& m_db;
    std::stop_token m_stop;
};

// In pieces, because writing a large file to disk takes long and cannot be stopped.
void syncFile(const QString& path, const std::stop_token& stop);

// Moments of a rewrite that the tests look at.
enum class RewriteStep { Copied, Checked, Synced, LeavingLog, LogLeft, Closed, Renamed, Reopened };

// Moments of erasing in pieces that the tests look at.
enum class EraseStep { Begun, TextsDeleted, BeforeCommit, Committed, Vacuumed, WrittenBack };

// Moments of the replacement by an empty history that the tests look at.
enum class ReplacementStep { NewMade, LogLeft, OldMoved, LogMoved, KeptMoved, NewInPlace };

// Creates a folder and those above it if they are missing, all for the user alone.
void createFolder(const QString& folder);
// Refuses files that are not ours or too new, without changing anything in them.
// Returns whether the history still has to be created.
bool checkOwner(const QString& path, std::size_t knownVersion);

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

    // Deletes the entries of one deletion with everything only they used. If that fails, they go on waiting.
    void eraseDeleted(qint64 deletion);
    // The same for the entries in the table `doomed`, inside a transaction.
    void chooseDoomed(const QList<qint64>& ids);
    void eraseDoomed(bool refill);
    int eraseSome(int entries, const std::stop_token& stop); // returns how many
    void eraseTexts(const std::stop_token& stop);
    HistoryStore::Waiting waiting();
    bool areLeftoversFew(); // from an earlier session
    void settleFailed();
    // Gives some of the free pages back and empties the write-ahead log, where erased data may still stand. It stays
    // pending as long as there are free pages, so that nobody pays at once for a large deletion.
    // Reports Busy if another process still reads the history after the given time.
    void cleanUp(int waitMs, const std::stop_token& stop = {});
    // Whether saving a copy shall leave the cleaning up to the pieces.
    bool isLogLarge() const;
    static bool isMuch(qint64 bytes, qint64 allBytes) { return bytes > 100'000 && bytes > allBytes / 100; }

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

    static void replaceByEmpty(const QString& path);
    // Goes on with a replacement in whose middle Clip has ended. From the renaming of the old history on there is no way back.
    static void finishReplacement(const QString& path);
    static std::function<void(ReplacementStep)> onReplacementStep; // for tests
    void reached(RewriteStep step)
    {
        if (onRewriteStep)
            onRewriteStep(step);
    }

    void reached(EraseStep step)
    {
        if (onEraseStep)
            onEraseStep(step);
    }

    const QString path;
    const std::size_t version; // of the schema
    std::function<void(RewriteStep)> onRewriteStep;
    std::function<void(EraseStep)> onEraseStep;
    Database db;
    static constexpr int busyWaitMs = 2'000;
    static constexpr int fewEntries = 10;
    bool cleanUpPending = true;
    bool isErasingInPieces = false; // somebody calls eraseSome() until nothing is left
    QSet<qint64> failedDeletions;   // that could not be erased, nor given to the pieces
    std::optional<qint64> textBytes; // of all entries, about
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
    static void onReplacementStep(std::function<void(ReplacementStep)> action)
    {
        HistoryStore::Private::onReplacementStep = std::move(action);
    }
    static void onEraseStep(HistoryStore& store, std::function<void(EraseStep)> action)
    {
        store.d->onEraseStep = std::move(action);
    }
};

} // namespace clip
