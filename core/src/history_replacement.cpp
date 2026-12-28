#include "store_access.hpp"

#include <QDir>
#include <QFileInfo>

#include <algorithm>
#include <cstdio>

#include <sys/stat.h>

namespace clip {

namespace {

const QString erasingSuffix = QStringLiteral(".erasing-");

// History files that have left their place, or shall leave it. Can take them back.
class Moves {
public:
    explicit Moves(QString path) : m_path(std::move(path)) {}

    // Gives the file a name under which it waits for being overwritten, always one that is still free.
    void moveAway(const QString& file)
    {
        QString name;
        do {
            name = m_path + erasingSuffix + QString::number(++m_number);
        } while (QFileInfo::exists(name) || QFileInfo(name).isSymLink());
        rename(file, name);
        ::chmod(QFile::encodeName(name).constData(), 0600); // the files of this version have it already
    }
    void rename(const QString& from, const QString& to)
    {
        if (std::rename(QFile::encodeName(from).constData(), QFile::encodeName(to).constData()) != 0)
            throw systemError();
        m_done << std::pair(from, to);
    }
    void takeBack()
    {
        for (; !m_done.isEmpty(); m_done.removeLast())
            std::rename(QFile::encodeName(m_done.last().second).constData(), QFile::encodeName(m_done.last().first).constData());
    }

private:
    const QString m_path;
    int m_number = 0;
    QList<std::pair<QString, QString>> m_done;
};

QStringList filesLike(const QString& path, const QString& pattern)
{
    const QDir folder = QFileInfo(path).dir();
    QStringList result;
    for (const QString& name : folder.entryList({pattern}, QDir::Files | QDir::Hidden | QDir::System, QDir::Name))
        result << folder.filePath(name);
    return result;
}

void syncFolder(const QString& path)
{
    Descriptor(QFileInfo(path).path(), O_RDONLY | O_DIRECTORY).sync();
}

// Everything after the renaming of the history itself. The new one gets its place last: as long as it has not, the
// replacement is not finished.
void finish(const QString& path, Moves& moves, const std::function<void(ReplacementStep)>& reached)
{
    // A log that stayed would be applied to the new history.
    for (const QString& suffix : {walSuffix, journalSuffix}) {
        if (QFileInfo::exists(path + suffix))
            moves.moveAway(path + suffix);
    }
    if (::unlink(QFile::encodeName(path + shmSuffix).constData()) != 0 && errno != ENOENT)
        throw systemError();
    reached(ReplacementStep::LogMoved);
    for (const QString& kept : filesLike(path, QFileInfo(path).completeBaseName() + QStringLiteral(".damaged-*")))
        moves.moveAway(kept);
    reached(ReplacementStep::KeptMoved);
    syncFolder(path);
    moves.rename(path + rewriteSuffix, path);
    syncFolder(path);
    reached(ReplacementStep::NewInPlace);
}

} // namespace

std::function<void(ReplacementStep)> HistoryStore::Private::onReplacementStep;

Result<HistoryStore::Opened> HistoryStore::startEmpty(const QString& path)
{
    try {
        Private::replaceByEmpty(path);
        return Opened{openFile(path, schemaSteps()), std::nullopt};
    } catch (const SqliteError& error) {
        return storeError(error);
    } catch (StoreError error) {
        return error;
    }
}

void HistoryStore::Private::replaceByEmpty(const QString& path)
{
    const auto reached = [](ReplacementStep step) {
        if (onReplacementStep)
            onReplacementStep(step);
    };
    const auto isDamage = [](const SqliteError& error) { return storeError(error) == StoreError::Damaged; };

    // Only the link would be replaced, and the entries would stay where it leads.
    if (QFileInfo(path).isSymLink())
        throw StoreError::NoAccess;
    createFolder(QFileInfo(path).path());
    const bool isThere = QFileInfo::exists(path);
    if (isThere && QFileInfo(path).size() > 0) {
        try {
            checkOwner(path, schemaSteps().size());
        } catch (const SqliteError& error) {
            if (!isDamage(error))
                throw;
        }
    }

    const QString made = path + rewriteSuffix;
    removeUnfinishedCopy(path);
    try {
        { const Descriptor created(made, O_WRONLY | O_CREAT | O_EXCL, 0600); }
        {
            Database db(made, SQLITE_OPEN_READWRITE);
            db.exec("PRAGMA auto_vacuum = INCREMENTAL");
            upgradeSchema(db, schemaSteps());
        }
        syncFile(made, {});
        syncFolder(path);
        reached(ReplacementStep::NewMade);

        if (isThere) {
            // As for a rewrite: this writes the log back and removes it, and is refused while anybody else has the history open.
            try {
                Database db(path, SQLITE_OPEN_READWRITE);
                sqlite3_busy_timeout(db.handle(), busyWaitMs);
                Statement mode = db.prepare("PRAGMA journal_mode = DELETE");
                if (!mode.step() || mode.text(0) != QStringLiteral("delete"))
                    throw StoreError::Busy;
            } catch (const SqliteError& error) {
                if (!isDamage(error))
                    throw;
            }
        }
        reached(ReplacementStep::LogLeft);

        Moves moves(path);
        try {
            if (isThere)
                moves.moveAway(path); // from here on everything goes
            reached(ReplacementStep::OldMoved);
            finish(path, moves, reached);
        } catch (...) {
            moves.takeBack();
            throw;
        }
    } catch (...) {
        try {
            removeUnfinishedCopy(path);
        } catch (StoreError) {
            // The next opening does it.
        }
        throw;
    }
}

void HistoryStore::Private::finishReplacement(const QString& path)
{
    // The new history waits for its place and the old one has left it: that is only so in the middle of a replacement.
    if (QFileInfo::exists(path) || !QFileInfo::exists(path + rewriteSuffix) || replacedFiles(path).isEmpty())
        return;
    Moves moves(path);
    finish(path, moves, [](ReplacementStep) {});
}

QStringList HistoryStore::replacedFiles(const QString& path)
{
    return filesLike(path, QFileInfo(path).fileName() + erasingSuffix + u'*');
}

Result<void> HistoryStore::overwrite(const QString& file, std::stop_token stop)
{
    try {
        {
            const Descriptor old(file, O_WRONLY | O_NOFOLLOW | O_NONBLOCK);
            struct stat info {};
            if (::fstat(old.number(), &info) != 0)
                throw systemError();
            if (!S_ISREG(info.st_mode))
                return StoreError::NoAccess;
            constexpr off_t piece = 8 << 20;
            const QByteArray zeros(1 << 20, '\0');
            try {
                for (off_t done = 0; done < info.st_size;) {
                    throwIfStopped(stop);
                    for (const off_t end = std::min(done + piece, info.st_size); done < end;) {
                        const ssize_t written = ::write(old.number(), zeros.constData(),
                                                        static_cast<size_t>(std::min<off_t>(zeros.size(), end - done)));
                        if (written < 0 && errno == EINTR)
                            continue;
                        if (written < 0)
                            throw systemError();
                        done += written;
                    }
                    old.sync(); // each piece, because all at the end would take long and could not be stopped
                }
            } catch (StoreError error) {
                // Only where zeros go to new blocks, as on Btrfs, they need space. There they would not reach the old data
                // anyway, and removing the file gives the space back.
                if (error != StoreError::DiskFull)
                    throw;
            }
            if (::ftruncate(old.number(), 0) != 0)
                throw systemError();
            old.sync();
        }
        if (::unlink(QFile::encodeName(file).constData()) != 0)
            throw systemError();
        return {};
    } catch (StoreError error) {
        return error;
    }
}

} // namespace clip
