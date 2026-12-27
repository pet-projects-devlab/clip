#include "store_access.hpp"

#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>

#include <algorithm>
#include <cstdio>
#include <fcntl.h>
#include <unistd.h>

namespace clip {

namespace {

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

void throwIfStopped(const std::stop_token& stop)
{
    if (stop.stop_requested())
        throw StoreError::Interrupted;
}

// While it exists, a request to stop ends whatever the connection is doing.
class Stoppable {
public:
    Stoppable(Database& db, const std::stop_token& stop) : m_db(db), m_stop(stop)
    {
        throwIfStopped(stop);
        sqlite3_progress_handler(m_db.handle(), 500, [](void* self) {
            return static_cast<Stoppable*>(self)->m_stop.stop_requested() ? 1 : 0;
        }, this);
    }
    ~Stoppable() { sqlite3_progress_handler(m_db.handle(), 0, nullptr, nullptr); }
    Stoppable(const Stoppable&) = delete;
    Stoppable& operator=(const Stoppable&) = delete;

private:
    Database& m_db;
    std::stop_token m_stop;
};

// In pieces, because writing a large file to disk takes long and cannot be stopped.
void syncFile(const QString& path, const std::stop_token& stop)
{
    constexpr off_t piece = 8 << 20;
    const Descriptor file(path, O_RDWR);
    const off_t size = QFileInfo(path).size();
    for (off_t start = 0; start < size; start += piece) {
        throwIfStopped(stop);
        const int failed = ::sync_file_range(file.number(), start, piece,
                                             SYNC_FILE_RANGE_WAIT_BEFORE | SYNC_FILE_RANGE_WRITE | SYNC_FILE_RANGE_WAIT_AFTER);
        if (failed && (errno == ENOSYS || errno == EINVAL || errno == ESPIPE))
            break; // not supported here
        if (failed) // must not be passed over: `fsync` does not report the same error again
            throw systemError();
    }
    throwIfStopped(stop);
    file.sync(); // only this one gives the guarantee
}

} // namespace

Result<bool> HistoryStore::isRewriteDue()
{
    return d->perform([&] { return d->isRewriteDue(); });
}

Result<void> HistoryStore::rewrite(std::stop_token stop)
{
    return d->perform([&] { d->rewrite(stop); });
}

bool HistoryStore::Private::isRewriteDue()
{
    return db.number("SELECT rewrite_due FROM upkeep") != 0;
}

void HistoryStore::Private::markRewriteDue()
{
    db.exec("UPDATE upkeep SET rewrite_due = 1 WHERE rewrite_due = 0");
}

void HistoryStore::Private::removeUnfinishedCopy(const QString& path)
{
    for (const char* suffix : {"", "-journal", "-wal", "-shm"}) {
        const QByteArray name = QFile::encodeName(path + rewriteSuffix) + suffix;
        if (::unlink(name.constData()) != 0 && errno != ENOENT)
            throw systemError();
    }
}

void HistoryStore::Private::rewrite(const std::stop_token& stop)
{
    throwIfStopped(stop);
    if (!isRewriteDue())
        return;
    const QString copy = path + rewriteSuffix;
    removeUnfinishedCopy(path);
    const auto removeCopy = qScopeGuard([this] {
        try {
            removeUnfinishedCopy(path);
        } catch (StoreError) {
            // The next rewrite or opening tries again.
        }
    });

    const qint64 othersBefore = db.number("PRAGMA data_version");
    writeCopy(copy, stop);
    reached(RewriteStep::Copied);
    checkCopy(copy, stop);
    reached(RewriteStep::Checked);
    syncFile(copy, stop);
    reached(RewriteStep::Synced);
    throwIfStopped(stop);
    exchange(copy, othersBefore);
}

void HistoryStore::Private::writeCopy(const QString& copy, const std::stop_token& stop)
{
    { const Descriptor created(copy, O_WRONLY | O_CREAT | O_EXCL, 0600); }
    const Stoppable stoppable(db, stop);
    // The copy is synced later, in pieces.
    db.exec("PRAGMA synchronous = OFF");
    const auto restore = qScopeGuard([this] { sqlite3_exec(db.handle(), "PRAGMA synchronous = FULL", nullptr, nullptr, nullptr); });
    db.run("VACUUM INTO ?", copy);
}

void HistoryStore::Private::checkCopy(const QString& copy, const std::stop_token& stop)
{
    const char* const entries = "SELECT count(*) FROM entry";
    try {
        Database copied(copy, SQLITE_OPEN_READWRITE);
        const Stoppable stoppable(copied, stop);
        copied.exec("PRAGMA synchronous = OFF; PRAGMA temp_store = MEMORY; PRAGMA secure_delete = ON");
        const auto isSound = [&] {
            try {
                Statement check = copied.prepare("PRAGMA quick_check(1)");
                return check.step() && check.text(0) == QStringLiteral("ok");
            } catch (const SqliteError& error) {
                if (storeError(error) == StoreError::Damaged)
                    return false;
                throw;
            }
        };
        const auto repairIndex = [&] {
            Transaction transaction(copied);
            refillIndex(copied);
            transaction.commit();
        };
        bool sound = isSound();
        if (!sound) {
            // Perhaps only the search index is damaged, and already in the history. It is made again here and not
            // there, because writing back the history's log could not be stopped.
            repairIndex();
            sound = isSound();
        }
        const bool complete = sound && copied.number("PRAGMA application_id") == clipApplicationId
            && copied.number("PRAGMA user_version") == db.number("PRAGMA user_version")
            && copied.number(entries) == db.number(entries);
        if (!complete)
            throw StoreError::CopyRejected;
        copied.exec("UPDATE upkeep SET rewrite_due = 0");
    } catch (const SqliteError& error) {
        if (storeError(error) == StoreError::Damaged)
            throw StoreError::CopyRejected; // the copy is damaged, not the history
        throw;
    }
}

void HistoryStore::Private::exchange(const QString& copy, qint64 othersBefore)
{
    // Leaving the write-ahead log writes it back completely and removes it. A log that stayed would be applied
    // to the new file. SQLite refuses while any other connection is open.
    const auto dataVersion = [&] { return db.number("PRAGMA data_version"); }; // changes when others write
    const auto leaveLog = [&] {
        // Asked before, because changing the journal mode changes this number too.
        if (dataVersion() != othersBefore)
            throw StoreError::Busy; // somebody has written since the copy was made
        Statement mode = db.prepare("PRAGMA journal_mode = DELETE");
        if (!mode.step() || mode.text(0) != QStringLiteral("delete"))
            throw StoreError::Busy;
        reached(RewriteStep::LeavingLog);
    };
    const auto replace = [&] {
        const qint64 others = dataVersion();
        reached(RewriteStep::LogLeft);
        const Descriptor folder(QFileInfo(path).path(), O_RDONLY | O_DIRECTORY);
        folder.sync(); // the log must be gone for good before the new file is there
        // What another program writes from here on until the exchange would be lost, so nothing slow may follow.
        // A journal is there while another program is writing; it would be applied to the new file.
        if (dataVersion() != others || QFileInfo::exists(path + walSuffix) || QFileInfo::exists(path + journalSuffix))
            throw StoreError::Busy;
        db.close();
        reached(RewriteStep::Closed);
        if (::rename(QFile::encodeName(copy).constData(), QFile::encodeName(path).constData()) != 0)
            throw systemError();
        reached(RewriteStep::Renamed);
        folder.sync();
    };

    std::exception_ptr failure;
    try {
        leaveLog();
        replace();
    } catch (...) {
        failure = std::current_exception();
    }
    // Also after a failure, to have the same settings as before.
    reconnect();
    if (failure)
        std::rethrow_exception(failure);
    reached(RewriteStep::Reopened);
}

} // namespace clip
