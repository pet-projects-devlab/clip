#pragma once

#include "offer.hpp"

#include <QDBusConnection>
#include <QDBusContext>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusUnixFileDescriptor>
#include <QDir>
#include <QTemporaryDir>
#include <QThread>

#include <atomic>
#include <functional>
#include <thread>

#include <pthread.h>
#include <signal.h>
#include <unistd.h>

namespace clip::test {

// A runtime folder of its own for this process.
class RuntimeFolder {
public:
    RuntimeFolder()
    {
        qputenv("XDG_RUNTIME_DIR", QFile::encodeName(m_folder.path()));
        REQUIRE(QDir(m_folder.path()).mkdir("clip"));
    }
    QString socket() const { return m_folder.filePath("clip/extension.sock"); }
    QString folder() const { return m_folder.filePath("clip"); }

private:
    QTemporaryDir m_folder;
};

// The extension's side of the connection. Lives in a thread of its own, because reading blocks the test's.
class ExtensionPart : public QObject, protected QDBusContext {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.clip.Extension1")
public:
    // Writes into the pipe and gives the answer; empty means none. Runs in a thread that nothing else uses.
    using Reading = std::function<QString(ExtensionPart&, int pipe)>;

    explicit ExtensionPart(const QString& socket) : m_socket(socket) {}
    ~ExtensionPart() override
    {
        QDBusConnection::disconnectFromPeer(m_name);
        isCancelled = true;
    }

    void begin()
    {
        static std::atomic<int> count = 0;
        m_name = QStringLiteral("played-extension-%1").arg(++count);
        QDBusConnection connection = QDBusConnection::connectToPeer("unix:path=" + m_socket, m_name);
        isConnected = connection.isConnected() && connection.registerObject("/org/clip/Extension", this, QDBusConnection::ExportScriptableSlots);
    }
    bool isStillConnected() const { return QDBusConnection(m_name).isConnected(); }
    void leave() { QDBusConnection::disconnectFromPeer(m_name); }
    void call(const QString& method, const QVariantList& values)
    {
        QDBusMessage message = QDBusMessage::createMethodCall({}, "/org/clip/Recorder", "org.clip.Recorder1", method);
        message.setArguments(values);
        auto* const watcher = new QDBusPendingCallWatcher(QDBusConnection(m_name).asyncCall(message, 60'000), this);
        connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher] {
            if (watcher->reply().type() == QDBusMessage::ReplyMessage)
                ++answers;
            watcher->deleteLater();
        });
    }

    // Gives all of it, as fast as it is taken; false if nobody takes it any more.
    static bool give(int pipe, const QByteArray& data)
    {
        for (qsizetype done = 0; done < data.size();) {
            const ssize_t count = ::write(pipe, data.constData() + done, static_cast<size_t>(data.size() - done));
            if (count > 0)
                done += count;
            else if (errno == EAGAIN)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            else
                return false;
        }
        return true;
    }

    Reading reading;
    std::atomic<bool> isConnected = false;
    std::atomic<bool> isCancelled = false;
    std::atomic<int> answers = 0;
    std::atomic<int> cancels = 0;

public slots:
    Q_SCRIPTABLE QString Read(const QString& format, const QDBusUnixFileDescriptor& pipe)
    {
        setDelayedReply(true);
        isCancelled = false;
        m_reading = std::jthread([this, format, call = message(), pipe = ::dup(pipe.fileDescriptor()), run = reading, name = m_name] {
            sigset_t signal; // of a pipe that nobody reads any more
            ::sigemptyset(&signal);
            ::sigaddset(&signal, SIGPIPE);
            ::pthread_sigmask(SIG_BLOCK, &signal, nullptr);
            const QString answer = run(*this, pipe);
            ::close(pipe);
            if (!answer.isEmpty())
                QDBusConnection(name).send(call.createReply(answer));
        });
        return {};
    }
    Q_SCRIPTABLE void Cancel()
    {
        ++cancels;
        isCancelled = true;
    }

private:
    const QString m_socket;
    QString m_name;
    std::jthread m_reading;
};

class PlayedExtension {
public:
    explicit PlayedExtension(const QString& socket) : part(new ExtensionPart(socket))
    {
        part->moveToThread(&m_thread);
        QObject::connect(&m_thread, &QThread::started, part, &ExtensionPart::begin);
        QObject::connect(&m_thread, &QThread::finished, part, &QObject::deleteLater);
        m_thread.start();
        REQUIRE(eventually([&] { return part->isConnected.load(); }));
    }
    ~PlayedExtension()
    {
        m_thread.quit();
        m_thread.wait();
    }

    void hello(uint number = 1) { call("Hello", {number, "test"}); }
    void changed(uint changes, bool present, bool refill, const QStringList& formats, const QString& programId = {},
                 const QString& programName = {}, const QStringList& recentIds = {})
    {
        call("Changed", {changes, present, refill, formats, programId, programName, recentIds});
    }
    void leave() { QMetaObject::invokeMethod(part, &ExtensionPart::leave, Qt::QueuedConnection); }

    ExtensionPart* const part;

private:
    void call(const QString& method, const QVariantList& values)
    {
        QMetaObject::invokeMethod(part, [part = part, method, values] { part->call(method, values); }, Qt::QueuedConnection);
    }

    QThread m_thread;
};

} // namespace clip::test
