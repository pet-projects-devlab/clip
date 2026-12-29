#pragma once

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QString>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

namespace clip::test {

// A copy of the extension in a data folder.
class ExtensionFiles {
public:
    explicit ExtensionFiles(const QString& dataFolder, const QByteArray& metadata = {})
        : m_folder(dataFolder + "/gnome-shell/extensions/clip@devlab.by")
    {
        REQUIRE(QDir().mkpath(m_folder));
        write(metadata);
    }
    ~ExtensionFiles() { QDir(m_folder).removeRecursively(); }
    void write(const QByteArray& metadata) const
    {
        QFile file(m_folder + "/metadata.json");
        REQUIRE(file.open(QIODevice::WriteOnly));
        REQUIRE(file.write(metadata) == metadata.size());
    }
    QByteArray metadata() const
    {
        QFile file(m_folder + "/metadata.json");
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }
    const QString& folder() const { return m_folder; }

private:
    const QString m_folder;
};

// Data folders of the user and of the system, empty at first.
class DataFolders {
public:
    DataFolders()
    {
        REQUIRE(QDir().mkpath(user()));
        REQUIRE(QDir().mkpath(system()));
        useUser(user());
        qputenv("XDG_DATA_DIRS", (system() + ":/usr/local/share:/usr/share").toUtf8());
    }
    ~DataFolders()
    {
        qputenv("XDG_DATA_HOME", m_userBefore);
        qputenv("HOME", m_homeBefore);
        if (m_systemBefore.isNull())
            qunsetenv("XDG_DATA_DIRS");
        else
            qputenv("XDG_DATA_DIRS", m_systemBefore);
    }
    QString root() const { return m_root.path(); }
    QString user() const { return root() + "/user"; }
    QString system() const { return root() + "/system"; }
    void useUser(const QString& folder) const { qputenv("XDG_DATA_HOME", folder.toUtf8()); }
    void useHome(const QString& folder) const { qputenv("HOME", folder.toUtf8()); }

private:
    const QTemporaryDir m_root;
    const QByteArray m_userBefore = qgetenv("XDG_DATA_HOME");
    const QByteArray m_homeBefore = qgetenv("HOME");
    const QByteArray m_systemBefore = qgetenv("XDG_DATA_DIRS");
};

} // namespace clip::test
