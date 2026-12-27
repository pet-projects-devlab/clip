#include "database.hpp"

namespace clip {

StoreError storeError(const SqliteError& error)
{
    switch (error.code & 0xff) {
    case SQLITE_FULL:
        return StoreError::DiskFull;
    case SQLITE_BUSY:
    case SQLITE_LOCKED:
        return StoreError::Busy;
    case SQLITE_CANTOPEN:
    case SQLITE_READONLY:
    case SQLITE_PERM:
        return StoreError::NoAccess;
    case SQLITE_CORRUPT:
    case SQLITE_NOTADB:
        return StoreError::Damaged;
    case SQLITE_INTERRUPT:
        return StoreError::Interrupted;
    default:
        return StoreError::Failed;
    }
}

Statement::Statement(sqlite3* db, const char* sql) : m_db(db)
{
    sqlite3_stmt* statement = nullptr;
    const int code = sqlite3_prepare_v2(db, sql, -1, &statement, nullptr);
    m_statement.reset(statement);
    check(code);
}

void Statement::bindInteger(int index, qint64 value)
{
    check(sqlite3_bind_int64(m_statement.get(), index, value));
}

void Statement::bind(int index, const QString& text)
{
    const QByteArray utf8 = text.toUtf8();
    check(sqlite3_bind_text64(m_statement.get(), index, utf8.constData(),
                              static_cast<sqlite3_uint64>(utf8.size()), SQLITE_TRANSIENT, SQLITE_UTF8));
}

void Statement::bind(int index, const QByteArray& blob)
{
    // constData() is never null, so empty data stays an empty value and does not become NULL.
    check(sqlite3_bind_blob64(m_statement.get(), index, blob.constData(),
                              static_cast<sqlite3_uint64>(blob.size()), SQLITE_TRANSIENT));
}

bool Statement::step()
{
    const int code = sqlite3_step(m_statement.get());
    if (code == SQLITE_ROW)
        return true;
    if (code != SQLITE_DONE)
        check(code);
    return false;
}

bool Statement::isNull(int column) const
{
    return sqlite3_column_type(m_statement.get(), column) == SQLITE_NULL;
}

qint64 Statement::integer(int column) const
{
    return sqlite3_column_int64(m_statement.get(), column);
}

QString Statement::text(int column) const
{
    const auto* data = reinterpret_cast<const char*>(sqlite3_column_text(m_statement.get(), column));
    return QString::fromUtf8(data, sqlite3_column_bytes(m_statement.get(), column));
}

QByteArray Statement::blob(int column) const
{
    const auto* data = static_cast<const char*>(sqlite3_column_blob(m_statement.get(), column));
    return QByteArray(data, sqlite3_column_bytes(m_statement.get(), column));
}

std::optional<qint64> Statement::optionalInteger(int column) const
{
    return isNull(column) ? std::nullopt : std::optional(integer(column));
}

void Statement::check(int code) const
{
    if (code != SQLITE_OK)
        throw SqliteError{sqlite3_extended_errcode(m_db)};
}

Database::Database(const QString& pathOrUri, int flags)
{
    sqlite3* db = nullptr;
    const int code = sqlite3_open_v2(pathOrUri.toUtf8().constData(), &db, flags, nullptr);
    m_db.reset(db); // also after a failure there is something to close
    if (code != SQLITE_OK)
        throw SqliteError{db ? sqlite3_extended_errcode(db) : code};
    sqlite3_extended_result_codes(db, 1);
}

void Database::exec(const char* sql)
{
    if (sqlite3_exec(handle(), sql, nullptr, nullptr, nullptr) != SQLITE_OK)
        throw SqliteError{sqlite3_extended_errcode(handle())};
}

Transaction::Transaction(Database& db) : m_db(db)
{
    m_db.exec("BEGIN IMMEDIATE");
}

Transaction::~Transaction()
{
    // Some errors make SQLite roll back by itself.
    if (!sqlite3_get_autocommit(m_db.handle()))
        sqlite3_exec(m_db.handle(), "ROLLBACK", nullptr, nullptr, nullptr);
}

void Transaction::commit()
{
    m_db.exec("COMMIT");
}

} // namespace clip
