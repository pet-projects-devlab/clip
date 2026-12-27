#pragma once

#include "file_checker.hpp"
#include "window_fixture.hpp"

#include <QDir>
#include <QFile>

namespace clip::test {

// Real files in a folder of the test.
class Files {
public:
    QString path(const QString& name = {}) const { return m_folder.path() + (name.isEmpty() ? QString() : u'/' + name); }
    static QByteArray uriOf(const QString& path) { return "file://" + QFile::encodeName(path).toPercentEncoding("/"); }
    void write(const QString& name, const QByteArray& data) const
    {
        REQUIRE(QDir().mkpath(QFileInfo(path(name)).path()));
        QFile file(path(name));
        REQUIRE(file.open(QIODevice::WriteOnly));
        REQUIRE(file.write(data) == data.size());
    }
    // As the recorder would note it now.
    FileDetails details(const QString& name) const
    {
        const app::FileFacts facts = app::statFile(QFile::encodeName(path(name)));
        REQUIRE(facts.found == app::FileFacts::Found::Yes);
        FileDetails details{uriOf(path(name)), facts.isFolder, {}, facts.modifiedMs};
        if (!facts.isFolder)
            details.size = facts.size;
        return details;
    }
    FileDetails made(const QString& name, const QByteArray& data = "0123456789") const
    {
        write(name, data);
        return details(name);
    }
    void remove(const QString& name) const { REQUIRE(QFile::remove(path(name))); }

private:
    QTemporaryDir m_folder;
};

inline NewEntry fileCopy(const QList<FileDetails>& files, qint64 copiedAtMs = 1'000)
{
    NewEntry copy;
    copy.files = files;
    copy.copiedAtMs = copiedAtMs;
    return copy;
}

inline NewEntry pictureCopy(const QByteArray& data, QSize size, const QByteArray& name = "image/png", qint64 copiedAtMs = 1'000)
{
    NewEntry copy;
    copy.formats = {{name, data}};
    copy.imageSize = size;
    copy.copiedAtMs = copiedAtMs;
    return copy;
}

} // namespace clip::test
