#pragma once

#include "store_access.hpp"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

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
    QString folder() const { return m_temporary.path() + QStringLiteral("/clip"); }
    QString path() const { return folder() + QStringLiteral("/history.db"); }
    QStringList names() const
    {
        return QDir(folder()).entryList(QDir::Files | QDir::Hidden, QDir::Name);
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

} // namespace clip::test
