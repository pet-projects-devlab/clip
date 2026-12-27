#include "store_access.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QUrl>

#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace clip {

namespace {

const auto walSuffix = QStringLiteral("-wal");
const auto shmSuffix = QStringLiteral("-shm");

StoreError systemError()
{
    switch (errno) {
    case EACCES:
    case EPERM:
    case EROFS:
        return StoreError::NoAccess;
    case ENOSPC:
    case EDQUOT:
        return StoreError::DiskFull;
    default:
        return StoreError::Failed;
    }
}

// Creates the folder and an empty file if they are missing.
void createFile(const QString& path)
{
    const QString folder = QFileInfo(path).path();
    if (!QFileInfo::exists(folder)) {
        QDir().mkpath(QFileInfo(folder).path());
        if (::mkdir(QFile::encodeName(folder).constData(), 0700) != 0 && errno != EEXIST)
            throw systemError();
    }
    const int file = ::open(QFile::encodeName(path).constData(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (file >= 0)
        ::close(file);
    else if (errno != EEXIST)
        throw systemError();
}

enum class FileKind { Empty, Database, Other };

FileKind fileKind(const QString& path)
{
    static const QByteArray mark("SQLite format 3", 16); // with its final zero byte
    const int file = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_CLOEXEC);
    if (file < 0)
        throw systemError();
    QByteArray start(mark.size(), '\0');
    const auto length = ::read(file, start.data(), static_cast<std::size_t>(start.size()));
    const StoreError error = systemError();
    ::close(file);
    if (length < 0)
        throw error;
    if (length == 0)
        return FileKind::Empty;
    return length == mark.size() && start == mark ? FileKind::Database : FileKind::Other;
}

// Refuses files that are not ours or too new, without changing anything in them.
// Returns whether the history still has to be created.
bool checkOwner(const QString& path, std::size_t knownVersion)
{
    // `immutable` keeps SQLite from creating files beside a foreign database. With a write-ahead log the
    // newest state, perhaps even the owner's mark, stands only there, so then it has to be read.
    QString uri = "file:" + QString::fromLatin1(QUrl::toPercentEncoding(path, "/")) + "?mode=ro";
    if (!QFileInfo::exists(path + walSuffix))
        uri += "&immutable=1";
    Database db(uri, SQLITE_OPEN_READONLY | SQLITE_OPEN_URI);
    const qint64 owner = db.number("PRAGMA application_id");
    if (owner == 0 && db.number("SELECT count(*) FROM sqlite_schema") == 0)
        return true; // creating it was interrupted
    if (owner != clipApplicationId)
        throw StoreError::NotClipHistory;
    if (db.number("PRAGMA user_version") > static_cast<qint64>(knownVersion))
        throw StoreError::NewerVersion;
    return false;
}

void restrictMode(const QString& path, mode_t mode)
{
    const QByteArray name = QFile::encodeName(path);
    struct stat info {};
    if (::stat(name.constData(), &info) != 0) {
        if (errno == ENOENT)
            return;
        throw systemError();
    }
    if ((info.st_mode & 077) != 0 && ::chmod(name.constData(), mode) != 0)
        throw systemError();
}

void restrictAccess(const QString& path)
{
    restrictMode(QFileInfo(path).path(), 0700);
    for (const QString& suffix : {QString(), walSuffix, shmSuffix})
        restrictMode(path + suffix, 0600);
}

} // namespace

QString defaultHistoryPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/clip/history.db");
}

HistoryStore::HistoryStore(std::unique_ptr<Private> priv) : d(std::move(priv)) {}

HistoryStore::~HistoryStore() = default;

Result<HistoryStore::Opened> HistoryStore::open(const QString& path)
{
    return open(path, schemaSteps());
}

Result<HistoryStore::Opened> HistoryStore::open(const QString& path, const SchemaSteps& steps)
{
    try {
        createFile(path);
        const FileKind kind = fileKind(path);
        if (kind == FileKind::Other)
            throw StoreError::Damaged;
        const bool isNew = kind == FileKind::Empty || checkOwner(path, steps.size());
        restrictAccess(path);

        auto priv = std::make_unique<Private>(path);
        Database& db = priv->db;
        sqlite3_busy_timeout(db.handle(), 2000);
        db.exec("PRAGMA foreign_keys = ON; PRAGMA secure_delete = ON");
        if (isNew) // has no effect, and gives no error, once the write-ahead log is on
            db.exec("PRAGMA auto_vacuum = INCREMENTAL");
        db.exec("PRAGMA journal_mode = WAL; PRAGMA synchronous = FULL");
        upgradeSchema(db, steps);
        priv->eraseDeleted();
        priv->cleanUp();
        return Opened{std::unique_ptr<HistoryStore>(new HistoryStore(std::move(priv))), std::nullopt};
    } catch (const SqliteError& error) {
        return storeError(error);
    } catch (StoreError error) {
        return error;
    }
}

void HistoryStore::Private::eraseDeleted()
{
    Transaction transaction(db);
    db.exec(R"sql(
        DELETE FROM entry_text WHERE entry_id IN (SELECT id FROM entry WHERE deletion IS NOT NULL);
        DELETE FROM entry_format WHERE entry_id IN (SELECT id FROM entry WHERE deletion IS NOT NULL);
        DELETE FROM entry_file WHERE entry_id IN (SELECT id FROM entry WHERE deletion IS NOT NULL);
        DELETE FROM entry WHERE deletion IS NOT NULL;
        DELETE FROM payload WHERE NOT EXISTS (SELECT 1 FROM entry_format WHERE payload_id = payload.id);
        DELETE FROM program WHERE NOT EXISTS (SELECT 1 FROM entry WHERE program_id = program.id);
    )sql");
    transaction.commit();
}

bool HistoryStore::Private::cleanUp()
{
    db.exec("PRAGMA incremental_vacuum");
    Statement checkpoint = db.prepare("PRAGMA wal_checkpoint(TRUNCATE)");
    return checkpoint.step() && checkpoint.integer(0) == 0;
}

} // namespace clip
