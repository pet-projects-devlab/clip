#include "store_access.hpp"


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
        Statement rows = d->db.prepare("SELECT id, position FROM entry WHERE deletion IS NULL AND pinned = 0"
                                       " AND (?1 IS NULL OR last_copied_at >= ?1) AND (?2 IS NULL OR last_copied_at < ?2)"
                                       " AND (?3 = 0 OR type = ?4) ORDER BY position",
                                       range.fromMs, range.toMs, range.picturesOnly, static_cast<int>(EntryType::Image));
        QList<EntryAt> result;
        while (rows.step())
            result << EntryAt{rows.integer(0), rows.integer(1)};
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

Result<HistoryStore::Waiting> HistoryStore::waiting()
{
    return d->perform([&] {
        Statement row = d->db.prepare("SELECT count(*), count(*) FILTER (WHERE deletion = ?) FROM entry WHERE deletion <= ?",
                                      static_cast<int>(Reason::Clearing), d->endedDeletion);
        row.step();
        return Waiting{row.integer(0), row.integer(1)};
    });
}

} // namespace clip
