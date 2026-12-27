#include "schema.hpp"

namespace clip {

namespace {

void createVersion1(Database& db)
{
    db.exec(R"sql(
        CREATE TABLE program(
            id INTEGER PRIMARY KEY,
            app_id TEXT NOT NULL UNIQUE,
            name TEXT NOT NULL);

        CREATE TABLE entry(
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            position INTEGER NOT NULL UNIQUE,       -- order of the list, independent of the clock
            first_copied_at INTEGER NOT NULL,       -- all times are UTC milliseconds
            last_copied_at INTEGER NOT NULL,
            program_id INTEGER REFERENCES program,
            type INTEGER NOT NULL,
            formatted INTEGER NOT NULL,
            pinned INTEGER NOT NULL DEFAULT 0,
            deletion INTEGER,                       -- number of the deletion that can still be undone
            title TEXT NOT NULL,
            size INTEGER NOT NULL,
            image_width INTEGER,
            image_height INTEGER,
            searchable_in_part INTEGER NOT NULL DEFAULT 0,
            identity BLOB NOT NULL);                -- equal for repeated copies
        CREATE INDEX entry_by_identity ON entry(identity);
        CREATE INDEX entry_by_program ON entry(program_id);
        CREATE INDEX entry_by_deletion ON entry(deletion) WHERE deletion IS NOT NULL;

        CREATE TABLE payload(
            id INTEGER PRIMARY KEY,
            sha256 BLOB NOT NULL UNIQUE,
            data BLOB NOT NULL);

        CREATE TABLE entry_format(
            entry_id INTEGER NOT NULL REFERENCES entry,
            ordinal INTEGER NOT NULL,
            name BLOB NOT NULL,
            payload_id INTEGER NOT NULL REFERENCES payload,
            PRIMARY KEY(entry_id, ordinal)) WITHOUT ROWID;
        CREATE INDEX entry_format_by_payload ON entry_format(payload_id);

        CREATE TABLE entry_file(
            entry_id INTEGER NOT NULL REFERENCES entry,
            ordinal INTEGER NOT NULL,
            uri BLOB NOT NULL,
            is_folder INTEGER,
            size INTEGER,
            modified_at INTEGER,
            PRIMARY KEY(entry_id, ordinal)) WITHOUT ROWID;

        CREATE TABLE upkeep(
            rewrite_due INTEGER NOT NULL);          -- the only row: whether the file may hold stale copies
        INSERT INTO upkeep VALUES (0);

        CREATE TABLE entry_text(
            entry_id INTEGER PRIMARY KEY REFERENCES entry,
            folded TEXT NOT NULL);
        CREATE VIRTUAL TABLE entry_search USING fts5(
            folded, content='entry_text', content_rowid='entry_id', tokenize='trigram case_sensitive 1');
        INSERT INTO entry_search(entry_search, rank) VALUES ('secure-delete', 1);

        CREATE TRIGGER entry_text_added AFTER INSERT ON entry_text BEGIN
            INSERT INTO entry_search(rowid, folded) VALUES (new.entry_id, new.folded);
        END;
        CREATE TRIGGER entry_text_changed AFTER UPDATE ON entry_text BEGIN
            INSERT INTO entry_search(entry_search, rowid, folded) VALUES ('delete', old.entry_id, old.folded);
            INSERT INTO entry_search(rowid, folded) VALUES (new.entry_id, new.folded);
        END;
    )sql");
    db.exec(removalTrigger);
    db.exec(QByteArray("PRAGMA application_id = " + QByteArray::number(clipApplicationId)).constData());
}

} // namespace

const SchemaSteps& schemaSteps()
{
    static const SchemaSteps steps{createVersion1};
    return steps;
}

void upgradeSchema(Database& db, const SchemaSteps& steps)
{
    for (auto version = static_cast<std::size_t>(db.number("PRAGMA user_version")); version < steps.size(); ++version) {
        Transaction transaction(db);
        steps[version](db);
        db.exec(QByteArray("PRAGMA user_version = " + QByteArray::number(qulonglong(version + 1))).constData());
        transaction.commit();
    }
}

} // namespace clip
