#pragma once

#include "clip/history_store.hpp"

#include <QByteArray>
#include <QString>

#include <sqlite3.h>

#include <concepts>
#include <memory>
#include <optional>

namespace clip {

// Thrown inside the library only; the public interface turns it into a StoreError.
struct SqliteError {
    int code; // extended result code
};

StoreError storeError(const SqliteError& error);

class Statement {
public:
    Statement(sqlite3* db, const char* sql);

    template <std::integral T>
    void bind(int index, T value) { bindInteger(index, static_cast<qint64>(value)); }
    void bind(int index, const QString& text);
    void bind(int index, const QByteArray& blob);
    template <class T>
    void bind(int index, const std::optional<T>& value)
    {
        if (value)
            bind(index, *value); // an unbound parameter is NULL
    }

    bool step(); // true while there is a row

    bool isNull(int column) const;
    qint64 integer(int column) const;
    QString text(int column) const;
    QByteArray blob(int column) const;
    std::optional<qint64> optionalInteger(int column) const;

private:
    struct Finalize {
        void operator()(sqlite3_stmt* statement) const { sqlite3_finalize(statement); }
    };

    void bindInteger(int index, qint64 value);
    void check(int code) const;

    sqlite3* m_db;
    std::unique_ptr<sqlite3_stmt, Finalize> m_statement;
};

class Database {
public:
    Database() = default; // closed
    Database(const QString& pathOrUri, int flags);

    // Runs one or several statements without parameters.
    void exec(const char* sql);

    template <class... Values>
    Statement prepare(const char* sql, const Values&... values)
    {
        Statement statement(handle(), sql);
        int index = 0;
        (statement.bind(++index, values), ...);
        return statement;
    }

    // Runs a statement to its end; returns the number of changed rows.
    template <class... Values>
    int run(const char* sql, const Values&... values)
    {
        Statement statement = prepare(sql, values...);
        while (statement.step()) {
        }
        return sqlite3_changes(handle());
    }

    // The first column of the first row.
    template <class... Values>
    qint64 number(const char* sql, const Values&... values)
    {
        Statement statement = prepare(sql, values...);
        return statement.step() ? statement.integer(0) : 0;
    }

    qint64 lastInsertId() const { return sqlite3_last_insert_rowid(handle()); }
    bool isOpen() const { return m_db != nullptr; }
    void close() { m_db.reset(); }
    sqlite3* handle() const { return m_db.get(); }

private:
    struct Close {
        void operator()(sqlite3* db) const { sqlite3_close_v2(db); }
    };

    std::unique_ptr<sqlite3, Close> m_db;
};

// Takes the write lock at once; rolls back unless committed.
class Transaction {
public:
    explicit Transaction(Database& db);
    ~Transaction();
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;

    void commit();

private:
    Database& m_db;
};

} // namespace clip
