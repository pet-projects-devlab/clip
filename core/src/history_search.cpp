#include "store_access.hpp"
#include "text.hpp"

#include <variant>
#include <vector>

namespace clip {

namespace {

// Inside quotes no character has a special meaning for the index.
QString quotedForIndex(QString word)
{
    return u'"' + word.replace(u'"', QStringLiteral("\"\"")) + u'"';
}

// The entries that match a query: what follows SELECT, and the values for its parameters.
struct Matching {
    QByteArray from = " FROM entry";
    QByteArray where = " WHERE entry.deletion IS NULL";
    std::vector<std::variant<qint64, QString>> values;

    void require(const QByteArray& condition, std::variant<qint64, QString> value)
    {
        where += " AND " + condition;
        values.push_back(std::move(value));
    }

    Statement select(Database& db, const QByteArray& columns, const QByteArray& rest = {}) const
    {
        Statement statement = db.prepare(("SELECT " + columns + from + where + rest).constData());
        int index = 0;
        for (const auto& value : values)
            std::visit([&](const auto& content) { statement.bind(++index, content); }, value);
        return statement;
    }
};

Matching matching(const Query& query)
{
    Matching result;
    QStringList quoted, shortWords;
    for (const QString& word : searchWords(query.words)) {
        if (word.toUcs4().size() >= 3)
            quoted << quotedForIndex(word);
        else
            shortWords << word;
    }
    // CROSS JOIN fixes the order of reading: from the index if it can be used, else from the newest entry on.
    if (!quoted.isEmpty()) {
        result.from = " FROM entry_search CROSS JOIN entry ON entry.id = entry_search.rowid";
        result.require("entry_search MATCH ?", quoted.join(QStringLiteral(" AND ")));
    }
    if (!shortWords.isEmpty())
        result.from += " CROSS JOIN entry_text ON entry_text.entry_id = entry.id";
    // In groups, because SQLite limits how deep a chain of conditions may be.
    for (qsizetype start = 0; start < shortWords.size(); start += 100) {
        const QStringList group = shortWords.mid(start, 100);
        result.where += " AND (" + QByteArrayList(group.size(), "instr(entry_text.folded, ?) > 0").join(" AND ") + ")";
        result.values.insert(result.values.end(), group.begin(), group.end());
    }

    if (!query.types.isEmpty()) {
        QByteArrayList types;
        for (const EntryType type : query.types)
            types << QByteArray::number(static_cast<int>(type));
        result.where += " AND entry.type IN (" + types.join(',') + ")";
    }
    if (query.pinnedOnly)
        result.where += " AND entry.pinned";
    if (query.programId)
        result.require("entry.program_id = (SELECT id FROM program WHERE app_id = ?)", *query.programId);
    if (query.fromMs)
        result.require("entry.last_copied_at >= ?", *query.fromMs);
    if (query.toMs)
        result.require("entry.last_copied_at < ?", *query.toMs);
    return result;
}

} // namespace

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

bool HistoryStore::Private::isIndexDamage(const SqliteError& error)
{
    if (error.code == SQLITE_CORRUPT_VTAB)
        return true;
    if ((error.code & 0xff) != SQLITE_CORRUPT || !db.isOpen())
        return false;
    // With a damaged structure record the index cannot even be opened, which gives the general code.
    try {
        db.prepare("SELECT rowid FROM entry_search");
        return false;
    } catch (const SqliteError&) {
        return true;
    }
}

void HistoryStore::Private::rebuildIndex()
{
    Transaction transaction(db);
    refillIndex(db);
    transaction.commit();
}

void HistoryStore::Private::refillIndex(Database& db)
{
    // An empty index, as FTS5 itself writes it; without a readable one it would refuse to rebuild.
    // "WHERE true" makes SQLite go row by row: without it all goes in one step, which takes long and cannot be stopped.
    db.exec("DELETE FROM entry_search_data WHERE true; DELETE FROM entry_search_idx WHERE true;"
            " INSERT INTO entry_search_data(id, block) VALUES (1, x''), (10, zeroblob(7))");
    db.exec("INSERT INTO entry_search(entry_search) VALUES ('rebuild')");
}

bool HistoryStore::Private::indexAnswers()
{
    for (const char* order : {"ASC", "DESC"}) {
        Statement text = db.prepare((QByteArray("SELECT entry_id, substr(folded, 1, 3) FROM entry_text"
                                                " WHERE substr(folded, 3, 1) <> '' ORDER BY entry_id ") + order + " LIMIT 1").constData());
        if (text.step()
            && db.number("SELECT count(*) FROM entry_search WHERE entry_search MATCH ? AND rowid = ?",
                         quotedForIndex(text.text(1)), text.integer(0)) == 0)
            return false;
    }
    return true;
}

Result<QList<EntrySummary>> HistoryStore::page(const Query& query, int limit, std::optional<qint64> beforePosition)
{
    return d->perform([&] {
        Matching matches = matching(query);
        if (beforePosition)
            matches.require("entry.position < ?", *beforePosition);
        // First only the ids: the rest of a summary would otherwise be read for every match, not for one page.
        Statement rows = matches.select(d->db, "entry.id", " ORDER BY entry.position DESC LIMIT "
                                                               + QByteArray::number(std::max(limit, 0)));
        QByteArrayList ids;
        while (rows.step())
            ids << QByteArray::number(rows.integer(0));
        return d->summaries("WHERE entry.id IN (" + ids.join(',') + ") ORDER BY entry.position DESC");
    });
}

Result<qint64> HistoryStore::count(const Query& query)
{
    return d->perform([&] {
        Statement row = matching(query).select(d->db, "count(*)");
        return row.step() ? row.integer(0) : 0;
    });
}

Result<QList<Program>> HistoryStore::programs()
{
    return d->perform([&] {
        Statement rows = d->db.prepare("SELECT program.app_id, program.name FROM program"
                                       " JOIN entry ON entry.program_id = program.id WHERE entry.deletion IS NULL"
                                       " GROUP BY program.id ORDER BY max(entry.position) DESC");
        QList<Program> programs;
        while (rows.step())
            programs << Program{rows.text(0), rows.text(1)};
        return programs;
    });
}

} // namespace clip
