#pragma once

#include "store_access.hpp"

#include <QDir>
#include <QFile>
#include <QStringList>
#include <QTemporaryDir>
#include <QUrl>

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_tostring.hpp>

#include <csignal>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

// Readable values in failed checks.
template <>
struct Catch::StringMaker<QString> {
    static std::string convert(const QString& text) { return '"' + text.toStdString() + '"'; }
};
template <>
struct Catch::StringMaker<QStringList> {
    static std::string convert(const QStringList& texts) { return "[" + texts.join(QStringLiteral(" | ")).toStdString() + "]"; }
};
template <>
struct Catch::StringMaker<QByteArray> {
    static std::string convert(const QByteArray& bytes)
    {
        return '"' + bytes.left(200).toPercentEncoding(" /:;<>=").toStdString() + '"';
    }
};
template <>
struct Catch::StringMaker<clip::StoreError> {
    static std::string convert(clip::StoreError error)
    {
        return "StoreError " + std::to_string(static_cast<int>(error));
    }
};
template <>
struct Catch::StringMaker<clip::EntryType> {
    static std::string convert(clip::EntryType type) { return "EntryType " + std::to_string(static_cast<int>(type)); }
};

namespace clip::test {

inline int modeOf(const QString& path)
{
    struct stat info {};
    return ::stat(QFile::encodeName(path).constData(), &info) == 0 ? static_cast<int>(info.st_mode & 07777) : -1;
}

inline void setMode(const QString& path, mode_t mode)
{
    REQUIRE(::chmod(QFile::encodeName(path).constData(), mode) == 0);
}

inline QByteArray bytesOf(const QString& path)
{
    QFile file(path);
    REQUIRE(file.open(QIODevice::ReadOnly));
    return file.readAll();
}

inline void overwrite(const QString& path, qint64 offset, const QByteArray& bytes)
{
    QFile file(path);
    REQUIRE(file.open(QIODevice::ReadWrite));
    REQUIRE(file.seek(offset));
    REQUIRE(file.write(bytes) == bytes.size());
}

// A history file in its own temporary folder.
class HistoryFile {
public:
    HistoryFile() = default;
    explicit HistoryFile(const QString& folderTemplate) : m_temporary(folderTemplate) {}

    QString folder() const { return m_temporary.path() + QStringLiteral("/clip"); }
    QString path() const { return folder() + QStringLiteral("/history.db"); }
    QStringList names() const
    {
        return QDir(folder()).entryList(QDir::Files | QDir::Hidden, QDir::Name);
    }

    // The contents of all files of the history, one after another.
    QByteArray allBytes() const
    {
        QByteArray bytes;
        for (const QString& name : names())
            bytes += bytesOf(folder() + '/' + name);
        return bytes;
    }

    std::unique_ptr<HistoryStore> open() const { return opened(HistoryStore::open(path())); }
    std::unique_ptr<HistoryStore> open(const SchemaSteps& steps) const
    {
        return opened(StoreAccess::open(path(), steps));
    }

private:
    static std::unique_ptr<HistoryStore> opened(Result<HistoryStore::Opened> result)
    {
        if (!result)
            FAIL("opening failed with " << Catch::StringMaker<StoreError>::convert(result.error()));
        return std::move(result.value().store);
    }

    QTemporaryDir m_temporary;
};

// Runs the action in a child process that then dies as if it had been killed.
template <class Action>
void inKilledProcess(Action action)
{
    const pid_t child = ::fork();
    REQUIRE(child >= 0);
    if (child == 0) {
        action();
        ::raise(SIGKILL);
    }
    int status = 0;
    REQUIRE(::waitpid(child, &status, 0) == child);
    REQUIRE(WIFSIGNALED(status));
    REQUIRE(WTERMSIG(status) == SIGKILL);
}

// Another process that uses the history at the same time. Create it before the history is opened here:
// SQLite's locks do not survive a fork.
class OtherProcess {
public:
    OtherProcess(const QString& path, const char* sql)
    {
        int toChild[2], toParent[2];
        REQUIRE(::pipe(toChild) == 0);
        REQUIRE(::pipe(toParent) == 0);
        m_child = ::fork();
        REQUIRE(m_child >= 0);
        if (m_child == 0) {
            ::close(toChild[1]);
            ::close(toParent[0]);
            char signal = 0;
            if (::read(toChild[0], &signal, 1) != 1)
                ::_exit(0);
            try {
                Database db(path, SQLITE_OPEN_READWRITE);
                db.exec(sql);
                if (::write(toParent[1], "y", 1) != 1 || ::read(toChild[0], &signal, 1) != 0)
                    ::_exit(1);
            } catch (const SqliteError&) {
                ::_exit(1);
            }
            ::_exit(0);
        }
        ::close(toChild[0]);
        ::close(toParent[1]);
        m_toChild = toChild[1];
        m_fromChild = toParent[0];
    }
    ~OtherProcess() { stop(); }

    // Returns when the process has run its statements and keeps its locks.
    void begin()
    {
        char answer = 0;
        REQUIRE(::write(m_toChild, "g", 1) == 1);
        REQUIRE(::read(m_fromChild, &answer, 1) == 1);
    }
    void finish() { REQUIRE(stop() == 0); }

private:
    int stop()
    {
        if (m_child < 0)
            return 0;
        ::close(m_toChild);
        ::close(m_fromChild);
        int status = 0;
        ::waitpid(m_child, &status, 0);
        m_child = -1;
        return status;
    }

    pid_t m_child = -1;
    int m_toChild = -1;
    int m_fromChild = -1;
};

template <class T>
T valueOf(Result<T> result)
{
    if (!result)
        FAIL("unexpected " << Catch::StringMaker<StoreError>::convert(result.error()));
    return std::move(result.value());
}

template <class T>
StoreError errorOf(const Result<T>& result)
{
    if (result)
        FAIL("an error was expected");
    return result.error();
}

inline NewEntry textCopy(const QString& text, qint64 copiedAtMs = 1)
{
    NewEntry copy;
    copy.formats = {{"text/plain", text.toUtf8()}};
    copy.copiedAtMs = copiedAtMs;
    return copy;
}

inline NewEntry formattedCopy(const QString& text, const QByteArray& html, qint64 copiedAtMs = 1)
{
    NewEntry copy = textCopy(text, copiedAtMs);
    copy.formats << Format{"text/html", html};
    return copy;
}

// Erases everything that waits and cleans up; returns the number of pieces.
inline int eraseAll(HistoryStore& store, int entries = 200)
{
    int pieces = 0;
    for (HistoryStore::Waiting left{1}; left.entries > 0 || left.isCleanUpLeft; ++pieces)
        left = valueOf(store.eraseSome(entries));
    return pieces;
}

inline QList<EntrySummary> listed(HistoryStore& store, const Query& query = {})
{
    return valueOf(store.page(query, 1'000));
}

} // namespace clip::test
