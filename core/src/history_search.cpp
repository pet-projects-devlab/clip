#include "store_access.hpp"

namespace clip {

const QByteArray HistoryStore::Private::summaryQuery = R"sql(
    SELECT entry.id, entry.position, entry.type, entry.formatted, entry.pinned, entry.searchable_in_part,
           entry.title, program.app_id, program.name, entry.first_copied_at, entry.last_copied_at, entry.size,
           entry.image_width, entry.image_height,
           (SELECT name FROM entry_format WHERE entry_id = entry.id AND CAST(name AS TEXT) LIKE 'image/%'
            ORDER BY ordinal LIMIT 1),
           (SELECT count(*) FROM entry_file WHERE entry_id = entry.id),
           (SELECT sum(size) FROM entry_file WHERE entry_id = entry.id)
    FROM entry LEFT JOIN program ON program.id = entry.program_id
)sql";

QList<EntrySummary> HistoryStore::Private::readSummaries(Statement& rows)
{
    QList<EntrySummary> result;
    while (rows.step()) {
        EntrySummary entry;
        entry.id = rows.integer(0);
        entry.position = rows.integer(1);
        entry.type = static_cast<EntryType>(rows.integer(2));
        entry.formatted = rows.integer(3) != 0;
        entry.pinned = rows.integer(4) != 0;
        entry.searchableInPart = rows.integer(5) != 0;
        entry.title = rows.text(6);
        if (!rows.isNull(7))
            entry.program = Program{rows.text(7), rows.text(8)};
        entry.firstCopiedMs = rows.integer(9);
        entry.lastCopiedMs = rows.integer(10);
        entry.size = rows.integer(11);
        if (!rows.isNull(12))
            entry.imageSize = QSize(static_cast<int>(rows.integer(12)), static_cast<int>(rows.integer(13)));
        entry.imageFormat = rows.blob(14);
        entry.fileCount = static_cast<int>(rows.integer(15));
        entry.filesSize = rows.optionalInteger(16);
        result << entry;
    }
    return result;
}

Result<QList<EntrySummary>> HistoryStore::page(const Query&, int limit, std::optional<qint64> beforePosition)
{
    return d->perform([&] {
        return d->summaries("WHERE entry.deletion IS NULL AND (?1 IS NULL OR entry.position < ?1)"
                            " ORDER BY entry.position DESC LIMIT ?2",
                            beforePosition, std::max(limit, 0));
    });
}

} // namespace clip
