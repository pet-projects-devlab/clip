#pragma once

#include "service_fixture.hpp"

#include <QDBusConnection>
#include <QDBusContext>
#include <QFile>
#include <QTemporaryDir>

namespace clip::test {

// An `xdg-open` that only notes what it is asked for. Qt looks for it once, so all tests share it.
class XdgOpen {
public:
    XdgOpen()
    {
        QFile script(folder() + "/xdg-open");
        if (!script.exists()) {
            REQUIRE(script.open(QIODevice::WriteOnly));
            script.write("#!/bin/sh\nprintf '%s %s\\n' \"$#\" \"$1\" >> \"${0%/*}/opened\"\n");
            script.close();
            REQUIRE(script.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        }
        QFile::remove(folder() + "/opened");
        qputenv("PATH", folder().toUtf8() + ':' + m_path);
    }
    ~XdgOpen() { qputenv("PATH", m_path); }

    // The paths, and nothing but addresses of files, one for every call.
    QList<QByteArray> opened() const
    {
        QFile file(folder() + "/opened");
        QList<QByteArray> paths;
        if (!file.open(QIODevice::ReadOnly))
            return paths;
        for (const QByteArray& line : file.readAll().split('\n')) {
            if (line.isEmpty())
                continue;
            REQUIRE(line.startsWith("1 file:///"));
            REQUIRE_FALSE((line.contains('#') || line.contains('?')));
            paths << QByteArray::fromPercentEncoding(line.sliced(9));
        }
        return paths;
    }

private:
    static QString folder()
    {
        static const QTemporaryDir folder;
        return folder.path();
    }
    const QByteArray m_path = qgetenv("PATH");
};

// The file manager on the bus of the test.
class FileManager : public QObject, protected QDBusContext {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.FileManager1")
public:
    enum class Answer { Good, Error, None };
    explicit FileManager(Answer answer = Answer::Good) : m_answer(answer)
    {
        REQUIRE(m_bus.registerObject("/org/freedesktop/FileManager1", this, QDBusConnection::ExportAllSlots));
        REQUIRE(m_bus.registerService("org.freedesktop.FileManager1"));
    }
    ~FileManager() override
    {
        m_bus.unregisterService("org.freedesktop.FileManager1");
        m_bus.unregisterObject("/org/freedesktop/FileManager1");
    }
    QStringList shown;

public slots:
    void ShowItems(const QStringList& addresses, const QString& activation)
    {
        CHECK(activation.isEmpty());
        shown << addresses;
        if (m_answer == Answer::Error)
            sendErrorReply(QDBusError::Failed, "no");
        else if (m_answer == Answer::None)
            setDelayedReply(true);
    }

private:
    const Answer m_answer;
    QDBusConnection m_bus = QDBusConnection::connectToBus(QDBusConnection::SessionBus, "file manager"); // of its own, as another program
};

} // namespace clip::test
