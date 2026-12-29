#include "store_access.hpp"

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>

#include <algorithm>

namespace clip {

namespace {

constexpr qint64 dayMs = 86'400'000;

// About what an entry takes in the file: its data, the folded text, the search index, which needs about one and a half
// times that text, and its rows.
const QByteArray weight = "(entry.size + 500 + ifnull((SELECT octet_length(folded) * 5 / 2 FROM entry_text"
                          " WHERE entry_id = entry.id), 0))";

} // namespace

Result<QList<HistoryStore::EntryAt>> HistoryStore::outdated(const KeepRules& rules, qint64 nowMs)
{
    return d->perform([&] { return d->outdated(rules, nowMs); });
}

qint64 HistoryStore::Private::usedBytes()
{
    const qint64 pages = db.number("PRAGMA page_count") - db.number("PRAGMA freelist_count");
    // Also without what can still be brought back: most of it goes soon, and nothing else shall go in its place.
    return pages * db.number("PRAGMA page_size")
        - db.number(("SELECT sum(" + weight + ") FROM entry WHERE deletion IS NOT NULL").constData());
}

QList<HistoryStore::EntryAt> HistoryStore::Private::outdated(const KeepRules& rules, qint64 nowMs)
{
    // The place in the list counts and not an entry's own time, which may be wrong. Everything below the lowest entry
    // that is surely young enough goes. If there is none, only the times are left.
    struct Age {
        std::optional<qint64> cutoff;
        std::optional<qint64> border;
        bool isOver(qint64 position, qint64 copiedAt) const { return cutoff && (border ? position < *border : copiedAt < *cutoff); }
    };
    const auto age = [&](std::optional<int> days) {
        Age age;
        if (days) {
            age.cutoff = nowMs - *days * dayMs;
            Statement lowest = db.prepare("SELECT min(position) FROM entry WHERE deletion IS NULL AND last_copied_at BETWEEN ? AND ?",
                                          *age.cutoff, nowMs);
            if (lowest.step())
                age.border = lowest.optionalInteger(0);
        }
        return age;
    };
    const Age all = age(rules.days), pictures = age(rules.pictureDays);
    if (!all.cutoff && !pictures.cutoff && !rules.entries && !rules.bytes)
        return {};

    struct Found {
        EntryAt entry;
        qint64 weight = 0;
        bool isOutdated = false;
    };
    QList<Found> found; // the newest first
    // The weight needs a look at every text, so only if it matters.
    Statement rows = db.prepare(("SELECT id, position, last_copied_at, type, " + (rules.bytes ? weight : QByteArray("0"))
                                 + " FROM entry WHERE deletion IS NULL AND pinned = 0 ORDER BY position DESC").constData());
    while (rows.step()) {
        const EntryAt entry{rows.integer(0), rows.integer(1)};
        const qint64 copiedAt = rows.integer(2);
        const bool isPicture = rows.integer(3) == static_cast<int>(EntryType::Image);
        const bool isOutdated = all.isOver(entry.position, copiedAt) || (isPicture && pictures.isOver(entry.position, copiedAt))
            || (rules.entries && found.size() >= *rules.entries);
        found << Found{entry, rows.integer(4), isOutdated};
    }
    if (rules.bytes) {
        qint64 used = usedBytes();
        for (const Found& one : std::as_const(found))
            used -= one.isOutdated ? one.weight : 0;
        for (auto one = found.rbegin(); one != found.rend() && used > *rules.bytes; ++one) {
            if (!std::exchange(one->isOutdated, true))
                used -= one->weight;
        }
    }
    QList<EntryAt> result;
    for (auto one = found.crbegin(); one != found.crend(); ++one) {
        if (one->isOutdated)
            result << one->entry;
    }
    return result;
}

Result<QList<HistoryStore::EntryAt>> HistoryStore::inRange(const Range& range)
{
    return d->perform([&] {
        std::optional<QString> programs;
        if (!range.programIds.isEmpty())
            programs = QString::fromUtf8(QJsonDocument(QJsonArray::fromStringList(range.programIds)).toJson(QJsonDocument::Compact));
        Statement rows = d->db.prepare("SELECT id, position FROM entry WHERE deletion IS NULL AND pinned = 0"
                                       " AND (?1 IS NULL OR last_copied_at >= ?1) AND (?2 IS NULL OR last_copied_at < ?2)"
                                       " AND (?3 = 0 OR type = ?4)"
                                       " AND (?5 IS NULL OR program_id IN (SELECT id FROM program WHERE app_id IN (SELECT value FROM json_each(?5))))"
                                       " ORDER BY position",
                                       range.fromMs, range.toMs, range.picturesOnly, static_cast<int>(EntryType::Image), programs);
        QList<EntryAt> result;
        while (rows.step())
            result << EntryAt{rows.integer(0), rows.integer(1)};
        return result;
    });
}

Result<QList<HistoryStore::ProgramCount>> HistoryStore::programCounts()
{
    return d->perform([&] {
        Statement rows = d->db.prepare("SELECT program.app_id, program.name, count(*) FILTER (WHERE entry.pinned = 0),"
                                       " count(*) FILTER (WHERE entry.pinned <> 0) FROM program"
                                       " JOIN entry ON entry.program_id = program.id WHERE entry.deletion IS NULL"
                                       " GROUP BY program.id ORDER BY max(entry.position) DESC");
        QList<ProgramCount> result;
        while (rows.step())
            result << ProgramCount{{rows.text(0), rows.text(1)}, rows.integer(2), rows.integer(3)};
        return result;
    });
}

Result<int> HistoryStore::hide(const QList<EntryAt>& entries, Reason reason)
{
    return d->perform([&] {
        Transaction transaction(d->db);
        int hidden = 0;
        for (const EntryAt& entry : entries)
            hidden += d->db.run("UPDATE entry SET deletion = ? WHERE id = ? AND position = ? AND pinned = 0 AND deletion IS NULL",
                                static_cast<int>(reason), entry.id, entry.position);
        transaction.commit();
        return hidden;
    });
}

Result<qint64> HistoryStore::pinnedBytes()
{
    return d->perform([&] {
        return d->db.number(("SELECT sum(" + weight + ") FROM entry WHERE deletion IS NULL AND pinned = 1").constData());
    });
}

Result<HistoryStore::Waiting> HistoryStore::waiting()
{
    return d->perform([&] {
        d->settleFailed();
        return d->waiting();
    });
}

HistoryStore::Waiting HistoryStore::Private::waiting()
{
    Waiting result;
    {
        Statement row = db.prepare("SELECT count(*), count(*) FILTER (WHERE deletion = ?) FROM entry WHERE deletion <= ?",
                                   static_cast<int>(Reason::Clearing), endedDeletion);
        row.step();
        result.entries = row.integer(0);
        result.cleared = row.integer(1);
    }
    if (result.entries > 0) {
        if (!textBytes) // reads a lot, and need not be exact
            textBytes = db.number("SELECT sum(octet_length(folded)) FROM entry_text");
        result.isMuch = isMuch(db.number("SELECT sum(octet_length(folded)) FROM entry_text"
                                         " WHERE entry_id IN (SELECT id FROM entry WHERE deletion <= ?)", endedDeletion), *textBytes);
    }
    result.isCleanUpLeft = cleanUpPending;
    isErasingInPieces = result.entries > 0 || cleanUpPending; // whoever asks goes on
    return result;
}

bool HistoryStore::Private::areLeftoversFew()
{
    Statement row = db.prepare("SELECT count(*), sum(size + ifnull((SELECT octet_length(folded) FROM entry_text"
                               " WHERE entry_id = entry.id), 0)) FROM entry WHERE deletion <= ?", endedDeletion);
    return row.step() && row.integer(0) <= fewEntries && row.integer(1) <= 100'000;
}

Result<HistoryStore::Waiting> HistoryStore::eraseSome(int entries, std::stop_token stop)
{
    return d->perform([&] {
        throwIfStopped(stop);
        d->settleFailed();
        const bool isErased = d->eraseSome(entries, stop) > 0;
        try {
            d->cleanUp(0, stop);
        } catch (const SqliteError&) {
            if (!isErased)
                throw;
        } catch (StoreError) {
            if (!isErased)
                throw;
        }
        return d->waiting(); // what is not cleaned up yet, the next piece does
    });
}

// Returns how many it has erased.
int HistoryStore::Private::eraseSome(int entries, const std::stop_token& stop)
{
    const Stoppable stoppable(db, stop);
    QList<qint64> ids;
    {
        qint64 text = 0, data = 0;
        Statement rows = db.prepare("SELECT id, size, ifnull((SELECT octet_length(folded) FROM entry_text WHERE entry_id = entry.id), 0)"
                                    " FROM entry WHERE deletion <= ? ORDER BY deletion = ? DESC, position DESC LIMIT ?",
                                    endedDeletion, static_cast<int>(Reason::Clearing), entries);
        while (rows.step()) {
            data += rows.integer(1);
            text += rows.integer(2);
            if (!ids.isEmpty() && (text > 100'000 || data > 16'000'000))
                break;
            ids << rows.integer(0);
        }
    }
    if (ids.isEmpty())
        return 0;
    reached(EraseStep::Begun);
    Transaction transaction(db);
    chooseDoomed(ids);
    eraseDoomed(false);
    reached(EraseStep::BeforeCommit);
    transaction.commit();
    reached(EraseStep::Committed);
    return static_cast<int>(ids.size());
}

Result<void> HistoryStore::eraseTexts(std::stop_token stop)
{
    return d->perform([&] { d->eraseTexts(stop); });
}

void HistoryStore::Private::eraseTexts(const std::stop_token& stop)
{
    throwIfStopped(stop);
    settleFailed();
    const Stoppable stoppable(db, stop);
    // The log becomes as large as the index, and nobody who saves a copy shall write it back.
    isErasingInPieces = true;
    db.exec("PRAGMA wal_autocheckpoint = 0");
    cleanUpPending = true; // also after a stop, which leaves the setting to the next one
    reached(EraseStep::Begun);
    Transaction transaction(db);
    db.exec("DROP TRIGGER entry_text_removed");
    db.run("DELETE FROM entry_text WHERE entry_id IN (SELECT id FROM entry WHERE deletion <= ?)", endedDeletion);
    reached(EraseStep::TextsDeleted);
    refillIndex(db);
    db.exec(removalTrigger);
    markRewriteDue();
    if (QFileInfo::exists(path + walSuffix))
        syncFile(path + walSuffix, stop); // so that little is left for the commit, which cannot be stopped there
    reached(EraseStep::BeforeCommit);
    transaction.commit();
    reached(EraseStep::Committed);
    textBytes.reset();
}

} // namespace clip
