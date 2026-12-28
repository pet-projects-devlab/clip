#include "store_access.hpp"
#include "text.hpp"

#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace clip {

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

namespace {

// Creates a folder and those above it if they are missing, all for the user alone.
void createFolder(const QString& folder)
{
    if (QFileInfo::exists(folder))
        return;
    createFolder(QFileInfo(folder).path());
    if (::mkdir(QFile::encodeName(folder).constData(), 0700) != 0 && errno != EEXIST)
        throw systemError();
}

// Creates the folder and an empty file if they are missing. An existing file is not opened here: closing it
// would drop the locks of a store that this process already has open on it.
void createFile(const QString& path)
{
    const QString folder = QFileInfo(path).path();
    createFolder(folder);
    if (QFileInfo::exists(path))
        return;
    const int file = ::open(QFile::encodeName(path).constData(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (file >= 0)
        ::close(file);
    else if (errno != EEXIST)
        throw systemError();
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

// Renames a damaged history and its log; returns the new name. Nothing is overwritten.
QString putAside(const QString& path)
{
    const QFileInfo file(path);
    const QString base = file.path() + u'/' + file.completeBaseName() + QStringLiteral(".damaged-")
        + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
    const QString ending = file.suffix().isEmpty() ? QString() : u'.' + file.suffix();
    const auto isTaken = [&](const QString& name) {
        return QFileInfo::exists(name) || QFileInfo::exists(name + walSuffix) || QFileInfo::exists(name + journalSuffix);
    };
    QString newPath = base + ending;
    for (int number = 2; isTaken(newPath); ++number)
        newPath = base + u'-' + QString::number(number) + ending;

    // The logs go first: a left-over log must never stand beside a new history.
    for (const QString& suffix : {walSuffix, journalSuffix, QString()}) {
        errno = 0;
        if (QFileInfo::exists(path + suffix) && !QFile::rename(path + suffix, newPath + suffix))
            throw systemError();
        restrictMode(newPath + suffix, 0600);
    }
    if (QFileInfo::exists(path + shmSuffix) && !QFile::remove(path + shmSuffix))
        throw systemError();
    return newPath;
}

enum class FormatKind { PlainText, Formatted, Image, Unknown };

FormatKind kindOf(const QByteArray& formatName)
{
    const QByteArray name = formatName.split(';').constFirst().trimmed().toLower();
    if (name == "text/plain")
        return FormatKind::PlainText;
    if (name.startsWith("image/"))
        return FormatKind::Image;
    for (const char* formatted : {"text/html", "text/rtf", "text/richtext", "application/rtf",
                                  "application/x-openoffice-embed-source-xml",
                                  "application/x-openoffice-objectdescriptor-xml"}) {
        if (name == formatted)
            return FormatKind::Formatted;
    }
    return FormatKind::Unknown;
}

// Everything that is stored about a copy, worked out before the history is locked.
struct PreparedEntry {
    QList<Format> formats;
    EntryType type = EntryType::Text;
    bool formatted = false;
    QString title;
    QString folded; // null if there is nothing to search
    bool searchableInPart = false;
    qint64 size = 0;
    std::optional<QSize> imageSize;
    QByteArray identity;
};

PreparedEntry prepare(const NewEntry& copy)
{
    PreparedEntry entry;
    const Format* plainText = nullptr;
    const Format* image = nullptr;
    entry.formats.reserve(copy.formats.size()); // keeps the pointers valid
    for (const Format& format : copy.formats) {
        const FormatKind kind = kindOf(format.name);
        if (kind == FormatKind::Unknown || format.data.isEmpty())
            continue;
        entry.formats << format;
        entry.size += format.data.size();
        if (kind == FormatKind::PlainText && !plainText)
            plainText = &entry.formats.constLast();
        if (kind == FormatKind::Image && !image)
            image = &entry.formats.constLast();
        if (kind == FormatKind::Formatted)
            entry.formatted = true;
    }
    if (entry.formats.isEmpty() && copy.files.isEmpty())
        throw StoreError::NothingToSave;

    const QString text = plainText ? QString::fromUtf8(plainText->data) : QString();
    if (!copy.files.isEmpty())
        entry.type = EntryType::Files;
    else if (plainText)
        entry.type = isWebAddress(text) ? EntryType::Link : EntryType::Text;
    else if (image)
        entry.type = EntryType::Image;

    if (entry.type == EntryType::Files || entry.type == EntryType::Image)
        entry.formatted = false;
    if (image)
        entry.imageSize = copy.imageSize;

    QString searchable = text;
    if (entry.type == EntryType::Files) {
        QStringList names, addresses;
        for (const FileDetails& file : copy.files) {
            addresses << readableAddress(file.uri);
            names << fileName(addresses.constLast());
        }
        entry.title = titleOf(names.join(QStringLiteral(", ")));
        searchable = addresses.join(u'\n');
        if (plainText)
            searchable += u'\n' + text;
    } else {
        entry.title = titleOf(text);
    }
    if (!searchable.isEmpty()) {
        const QString beginning = firstCharacters(searchable, searchableCharacters);
        entry.searchableInPart = beginning.size() < searchable.size();
        entry.folded = folded(beginning);
    }

    QCryptographicHash identity(QCryptographicHash::Sha256);
    switch (entry.type) {
    case EntryType::Files:
        identity.addData("files");
        for (const FileDetails& file : copy.files) {
            identity.addData("\n");
            identity.addData(file.uri);
        }
        break;
    case EntryType::Image:
        identity.addData("image\n");
        identity.addData(image->data);
        break;
    case EntryType::Text:
    case EntryType::Link:
        identity.addData(entry.formatted ? "text formatted " : "text plain ");
        identity.addData(plainText ? "text\n" : "other\n");
        identity.addData(plainText ? plainText->data : entry.formats.constFirst().data);
        break;
    }
    entry.identity = identity.result();
    return entry;
}

std::optional<qint64> programId(Database& db, const std::optional<Program>& program)
{
    if (!program)
        return std::nullopt;
    db.run("INSERT INTO program(app_id, name) VALUES (?, ?) ON CONFLICT(app_id) DO UPDATE SET name = excluded.name",
           program->id, program->name);
    return db.number("SELECT id FROM program WHERE app_id = ?", program->id);
}

void insertContents(Database& db, qint64 id, const PreparedEntry& entry, const QList<FileDetails>& files)
{
    int ordinal = 0;
    for (const Format& format : entry.formats) {
        const QByteArray sha256 = QCryptographicHash::hash(format.data, QCryptographicHash::Sha256);
        db.run("INSERT INTO payload(sha256, data) VALUES (?, ?) ON CONFLICT(sha256) DO NOTHING", sha256, format.data);
        db.run("INSERT INTO entry_format(entry_id, ordinal, name, payload_id)"
               " VALUES (?, ?, ?, (SELECT id FROM payload WHERE sha256 = ?))",
               id, ordinal++, format.name, sha256);
    }
    ordinal = 0;
    for (const FileDetails& file : files) {
        db.run("INSERT INTO entry_file(entry_id, ordinal, uri, is_folder, size, modified_at) VALUES (?, ?, ?, ?, ?, ?)",
               id, ordinal++, file.uri, file.isFolder, file.size, file.modifiedMs);
    }
    // A repeated text is the same text, so its index usually stays as it is.
    if (!entry.folded.isNull())
        db.run("INSERT INTO entry_text(entry_id, folded) VALUES (?1, ?2) ON CONFLICT(entry_id)"
               " DO UPDATE SET folded = excluded.folded WHERE folded <> excluded.folded", id, entry.folded);
}

QList<qint64> integers(Statement rows)
{
    QList<qint64> result;
    while (rows.step())
        result << rows.integer(0);
    return result;
}

// Returns whether anything was removed.
bool removeUnused(Database& db, const QList<qint64>& payloads)
{
    int removed = 0;
    for (const qint64 payload : payloads)
        removed += db.run("DELETE FROM payload WHERE id = ?1 AND NOT EXISTS (SELECT 1 FROM entry_format WHERE payload_id = ?1)", payload);
    return removed > 0;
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
        return Opened{openFile(path, steps), std::nullopt};
    } catch (const SqliteError& error) {
        if (storeError(error) != StoreError::Damaged)
            return storeError(error);
    } catch (StoreError error) {
        if (error != StoreError::Damaged)
            return error;
    }
    return replaceDamaged(path);
}

Result<HistoryStore::Opened> HistoryStore::replaceDamaged(const QString& path)
{
    try {
        const QString damagedFile = putAside(path);
        return Opened{openFile(path, schemaSteps()), damagedFile};
    } catch (const SqliteError& error) {
        return storeError(error);
    } catch (StoreError error) {
        return error;
    }
}

std::unique_ptr<HistoryStore> HistoryStore::openFile(const QString& path, const SchemaSteps& steps)
{
    createFile(path);
    const bool isNew = QFileInfo(path).size() == 0 || checkOwner(path, steps.size());
    restrictAccess(path);
    Private::removeUnfinishedCopy(path);

    auto priv = std::make_unique<Private>(path, steps.size());
    priv->connect(isNew);
    Database& db = priv->db;
    upgradeSchema(db, steps);
    if (!priv->withIndexRepair([&] { return priv->indexAnswers(); }))
        priv->rebuildIndex();
    // Never below 0: entries that are gone for good have the numbers of their reason.
    priv->lastDeletion = priv->endedDeletion
        = std::max<qint64>(0, db.number("SELECT max(deletion) FROM entry WHERE deletion IS NOT NULL"));
    try {
        // More would make the opening slow.
        priv->withIndexRepair([&] {
            if (priv->areLeftoversFew())
                priv->eraseSome(Private::fewEntries, {});
        });
        priv->cleanUp(Private::busyWaitMs);
    } catch (const SqliteError& error) {
        // Neither another process nor a full disk is a reason to refuse the history. What is deleted stays
        // hidden, and the pieces finish the work.
        if (storeError(error) != StoreError::Busy && storeError(error) != StoreError::DiskFull)
            throw;
    }
    return std::unique_ptr<HistoryStore>(new HistoryStore(std::move(priv)));
}

void HistoryStore::Private::connect(bool isNew)
{
    Database opened(path, SQLITE_OPEN_READWRITE);
    sqlite3_busy_timeout(opened.handle(), busyWaitMs);
    opened.exec("PRAGMA foreign_keys = ON; PRAGMA secure_delete = ON;"
                " PRAGMA temp_store = MEMORY"); // sorting must not leave texts in files elsewhere
    if (isNew) // has no effect, and gives no error, once the write-ahead log is on
        opened.exec("PRAGMA auto_vacuum = INCREMENTAL");
    opened.exec("PRAGMA journal_mode = WAL; PRAGMA synchronous = FULL");
    // A process that was killed while it left the write-ahead log can leave a journal without content. With the
    // log on and this connection open, nobody can be using one.
    if (::unlink(QFile::encodeName(path + journalSuffix).constData()) != 0 && errno != ENOENT)
        throw systemError();
    db = std::move(opened);
}

void HistoryStore::Private::reconnect()
{
    db.close();
    if (!QFileInfo::exists(path))
        throw StoreError::NoAccess;
    if (QFileInfo(path).size() == 0 || checkOwner(path, version))
        throw StoreError::Damaged;
    connect(false);
}

Result<qint64> HistoryStore::add(const NewEntry& copy)
{
    return d->perform([&] {
        const PreparedEntry entry = prepare(copy);
        const std::optional<int> width = entry.imageSize ? std::optional(entry.imageSize->width()) : std::nullopt;
        const std::optional<int> height = entry.imageSize ? std::optional(entry.imageSize->height()) : std::nullopt;
        Database& db = d->db;

        Transaction transaction(db);
        const std::optional<qint64> program = programId(db, copy.program);
        // 0 if the same thing was not copied before.
        qint64 id = db.number("SELECT id FROM entry WHERE identity = ? ORDER BY position DESC LIMIT 1", entry.identity);
        QList<qint64> replaced;
        if (id == 0) {
            db.run("INSERT INTO entry(position, first_copied_at, last_copied_at, type, formatted, title, size, identity)"
                   " VALUES (0, ?1, ?1, 0, 0, '', 0, ?2)", copy.copiedAtMs, entry.identity);
            id = db.lastInsertId();
        } else {
            replaced = integers(db.prepare("SELECT DISTINCT payload_id FROM entry_format WHERE entry_id = ?", id));
            db.run("DELETE FROM entry_format WHERE entry_id = ?", id);
            db.run("DELETE FROM entry_file WHERE entry_id = ?", id);
        }
        db.run("UPDATE entry SET position = (SELECT max(position) + 1 FROM entry), last_copied_at = ?2,"
               // An unknown program does not replace a known one.
               " program_id = CASE WHEN ?3 IS NULL AND deletion IS NULL THEN program_id ELSE ?3 END,"
               " type = ?4, formatted = ?5, title = ?6, size = ?7, image_width = ?8, image_height = ?9,"
               " searchable_in_part = ?10,"
               // A deleted entry comes back as a new one.
               " pinned = CASE WHEN deletion IS NULL THEN pinned ELSE 0 END,"
               " first_copied_at = CASE WHEN deletion IS NULL THEN first_copied_at ELSE ?2 END, deletion = NULL"
               " WHERE id = ?1",
               id, copy.copiedAtMs, program, static_cast<int>(entry.type), entry.formatted, entry.title, entry.size,
               width, height, entry.searchableInPart);
        insertContents(db, id, entry, copy.files);
        if (removeUnused(db, replaced)) {
            d->cleanUpPending = true;
            d->markRewriteDue();
        }
        transaction.commit();

        if (d->cleanUpPending && !d->isLogLarge()) {
            try {
                d->cleanUp(0);
            } catch (const SqliteError&) {
                // The entry is saved. The next save, erase or opening tries again.
            }
        }
        return id;
    });
}

Result<Entry> HistoryStore::entry(qint64 id)
{
    return d->perform([&] {
        const QList<EntrySummary> found = d->summaries("WHERE entry.id = ? AND entry.deletion IS NULL", id);
        if (found.isEmpty())
            throw StoreError::NotFound;
        Entry entry{found.first(), {}, {}};

        Statement formats = d->db.prepare("SELECT name, data FROM entry_format JOIN payload ON payload.id = payload_id"
                                          " WHERE entry_id = ? ORDER BY ordinal", id);
        while (formats.step())
            entry.formats << Format{formats.blob(0), formats.blob(1)};

        Statement files = d->db.prepare("SELECT uri, is_folder, size, modified_at FROM entry_file"
                                        " WHERE entry_id = ? ORDER BY ordinal", id);
        while (files.step()) {
            const auto isFolder = files.isNull(1) ? std::nullopt : std::optional(files.integer(1) != 0);
            entry.files << FileDetails{files.blob(0), isFolder, files.optionalInteger(2), files.optionalInteger(3)};
        }
        return entry;
    });
}

Result<void> HistoryStore::setPinned(qint64 id, bool pinned)
{
    return d->perform([&] {
        if (d->db.run("UPDATE entry SET pinned = ? WHERE id = ? AND deletion IS NULL", pinned, id) == 0)
            throw StoreError::NotFound;
    });
}

Result<qint64> HistoryStore::remove(const QList<qint64>& ids)
{
    return d->perform([&] {
        Transaction transaction(d->db);
        const qint64 deletion = d->lastDeletion + 1;
        for (const qint64 id : ids)
            d->db.run("UPDATE entry SET deletion = ? WHERE id = ? AND deletion IS NULL", deletion, id);
        transaction.commit();
        d->lastDeletion = deletion;
        return deletion;
    });
}

Result<int> HistoryStore::restore(qint64 deletion)
{
    return d->perform([&] {
        return d->db.run("UPDATE entry SET deletion = NULL WHERE deletion = ? AND deletion > ?", deletion, d->endedDeletion);
    });
}

Result<void> HistoryStore::erase(qint64 deletion)
{
    return d->perform([&] {
        d->eraseDeleted(deletion);
        d->cleanUp(Private::busyWaitMs);
    });
}

void HistoryStore::Private::eraseDeleted(qint64 deletion)
{
    if (db.number("SELECT EXISTS (SELECT 1 FROM entry WHERE deletion = ?)", deletion) == 0)
        return;
    try {
        Transaction transaction(db);
        chooseDoomed(integers(db.prepare("SELECT id FROM entry WHERE deletion = ?", deletion)));
        // Taking a text out of the index costs fifty to a hundred times as much as putting one in, so for much text it is
        // quicker to index the rest anew.
        eraseDoomed(isMuch(db.number("SELECT sum(octet_length(folded)) FROM entry_text WHERE entry_id IN (SELECT id FROM doomed)"),
                           db.number("SELECT sum(octet_length(folded)) FROM entry_text")));
        transaction.commit();
    } catch (const SqliteError&) {
        failedDeletions << deletion;
        settleFailed();
        throw;
    }
}

void HistoryStore::Private::settleFailed()
{
    for (auto deletion = failedDeletions.begin(); deletion != failedDeletions.end();) {
        try {
            db.run("UPDATE entry SET deletion = ? WHERE deletion = ?", static_cast<int>(Reason::Limit), *deletion);
            deletion = failedDeletions.erase(deletion);
        } catch (const SqliteError&) {
            return; // the next piece tries again; until then it stays hidden
        }
    }
}

void HistoryStore::Private::chooseDoomed(const QList<qint64>& ids)
{
    db.exec("CREATE TEMP TABLE IF NOT EXISTS doomed(id INTEGER PRIMARY KEY); DELETE FROM doomed");
    for (const qint64 id : ids)
        db.run("INSERT INTO doomed VALUES (?)", id);
}

void HistoryStore::Private::eraseDoomed(bool refill)
{
    const QList<qint64> payloads
        = integers(db.prepare("SELECT DISTINCT payload_id FROM entry_format WHERE entry_id IN (SELECT id FROM doomed)"));
    if (refill)
        db.exec("DROP TRIGGER entry_text_removed");
    db.exec("DELETE FROM entry_text WHERE entry_id IN (SELECT id FROM doomed)");
    if (refill) {
        refillIndex(db);
        db.exec(removalTrigger);
    }
    db.exec(R"sql(
        DELETE FROM entry_format WHERE entry_id IN (SELECT id FROM doomed);
        DELETE FROM entry_file WHERE entry_id IN (SELECT id FROM doomed);
        DELETE FROM entry WHERE id IN (SELECT id FROM doomed);
        DELETE FROM program WHERE NOT EXISTS (SELECT 1 FROM entry WHERE program_id = program.id);
    )sql");
    removeUnused(db, payloads);
    cleanUpPending = true;
    markRewriteDue();
}

void HistoryStore::Private::cleanUp(int waitMs, const std::stop_token& stop)
{
    sqlite3_busy_timeout(db.handle(), waitMs);
    const auto restoreWait = qScopeGuard([this] { sqlite3_busy_timeout(db.handle(), busyWaitMs); });
    const Stoppable stoppable(db, stop);
    // Writing back the log does not look at the progress handler.
    const std::stop_callback interrupt(stop, [this] { sqlite3_interrupt(db.handle()); });
    db.exec("PRAGMA incremental_vacuum(2000)");
    throwIfStopped(stop);
    reached(EraseStep::Vacuumed);
    Statement checkpoint = db.prepare("PRAGMA wal_checkpoint(TRUNCATE)");
    if (checkpoint.step() && checkpoint.integer(0) != 0)
        throw SqliteError{SQLITE_BUSY};
    reached(EraseStep::WrittenBack);
    cleanUpPending = db.number("PRAGMA freelist_count") > 0;
    db.exec("PRAGMA wal_autocheckpoint = 1000"); // eraseTexts() has switched it off
}

bool HistoryStore::Private::isLogLarge() const
{
    return isErasingInPieces && QFileInfo(path + walSuffix).size() > 16'000'000;
}

} // namespace clip
