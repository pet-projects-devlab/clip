#pragma once

#include "helpers.hpp"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

namespace clip::test {

// Clip's settings in a folder of their own.
class SettingsFile {
public:
    QString folder() const { return m_temporary.path() + "/config/clip"; }
    QString path() const { return folder() + "/clip.conf"; }
    void write(const QByteArray& bytes) const
    {
        REQUIRE(QDir().mkpath(folder()));
        QFile file(path());
        REQUIRE(file.open(QIODevice::WriteOnly));
        REQUIRE(file.write(bytes) == bytes.size());
    }
    QStringList names() const { return QDir(folder()).entryList(QDir::Files | QDir::Hidden, QDir::Name); }

private:
    QTemporaryDir m_temporary;
};

} // namespace clip::test
