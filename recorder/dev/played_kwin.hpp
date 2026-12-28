#pragma once

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusVirtualObject>
#include <QFile>
#include <QRegularExpression>
#include <QStringList>
#include <QThread>

#include <atomic>
#include <chrono>
#include <mutex>

namespace clip::test {

// The part of KWin that loads scripts and tells the active window, on a connection and in a thread of its own.
class PlayedKWin {
public:
    enum class Runs { AtRun, AtStart, Never };
    struct Behaviour {
        int refusals = 0; // so often the name of the script is still taken
        bool failsToLoad = false;
        Runs runs = Runs::AtRun;
        const char* silentAt = ""; // the call that is never answered
    };

    PlayedKWin() : PlayedKWin(Behaviour()) {}
    explicit PlayedKWin(const Behaviour& behaviour)
        : m_name(QStringLiteral("played-kwin-%1").arg(++s_count)), m_scripting(new Scripting(behaviour, m_name))
    {
        m_scripting->moveToThread(&m_thread);
        QObject::connect(&m_thread, &QThread::finished, m_scripting, &QObject::deleteLater);
        m_thread.start();
        inThread([this] { m_scripting->appear(); });
    }
    ~PlayedKWin()
    {
        inThread([this] { QDBusConnection::disconnectFromBus(m_name); });
        m_thread.quit();
        m_thread.wait();
    }

    // Returns when the report is on its way. Then the main thread is busy for a while.
    void activate(const QString& desktopFile, std::chrono::milliseconds busy = {})
    {
        inThread([&] { m_scripting->report({QStringLiteral("window"), desktopFile, desktopFile, QStringLiteral("false"), QStringLiteral("false"),
                                                 QStringLiteral("0"), QStringLiteral("false")}); });
        if (busy.count() > 0)
            QMetaObject::invokeMethod(m_scripting, [busy] { QThread::sleep(busy); }, Qt::QueuedConnection);
    }

private:
    class Scripting : public QDBusVirtualObject {
    public:
        template <class Action>
        auto under(Action action) const
        {
            const std::scoped_lock lock(m_mutex);
            return action();
        }

        Scripting(const Behaviour& behaviour, const QString& name) : m_behaviour(behaviour), m_name(name) {}

        void appear()
        {
            QDBusConnection bus = QDBusConnection::connectToBus(QDBusConnection::SessionBus, m_name);
            bus.registerVirtualObject(QStringLiteral("/Scripting"), this, QDBusConnection::SubPath);
            if (!bus.registerService(QStringLiteral("org.kde.KWin")))
                qFatal("there is another KWin on this bus");
        }
        QString introspect(const QString&) const override { return {}; }
        bool handleMessage(const QDBusMessage& message, const QDBusConnection& bus) override
        {
            const QString what = message.member();
            const QVariantList values = message.arguments();
            const QString name = values.isEmpty() ? QString() : values.last().toString();
            under([&] { return calls << (name.isEmpty() ? what : what + u' ' + name); });
            if (what == QLatin1StringView(m_behaviour.silentAt)) {
                message.setDelayedReply(true);
                return true;
            }
            if (what == u"unloadScript")
                return bus.send(message.createReply(!std::exchange(m_file, {}).isEmpty()));
            if (what == u"loadScript") {
                if (m_behaviour.failsToLoad)
                    return bus.send(message.createErrorReply(QStringLiteral("org.example.Refused"), QStringLiteral("no")));
                if (m_behaviour.refusals-- > 0)
                    return bus.send(message.createReply(-1));
                m_file = values.first().toString();
                under([&] { return permissions = QFile(m_file).permissions(); });
                return bus.send(message.createReply(0));
            }
            if (what != u"run" && what != u"start")
                return false;
            if (m_behaviour.runs == (what == u"run" ? Runs::AtRun : Runs::AtStart))
                run();
            return bus.send(message.createReply());
        }
        void report(const QVariantList& window)
        {
            m_active = window;
            if (receiver.isEmpty())
                return;
            QDBusMessage call = QDBusMessage::createMethodCall(receiver, QStringLiteral("/org/clip/ActiveWindow"),
                                                               QStringLiteral("org.clip.ActiveWindow"), QStringLiteral("Report"));
            call.setArguments(m_active);
            QDBusConnection(m_name).asyncCall(call);
        }

        QStringList calls;
        QByteArray script;
        QFile::Permissions permissions;
        QString receiver; // to which the script reports

    private:
        void run()
        {
            QFile file(m_file);
            if (!file.open(QIODevice::ReadOnly))
                return;
            under([&] {
                script = file.readAll();
                receiver = QRegularExpression(QStringLiteral("callDBus\\(\"([^\"]+)\"")).match(QString::fromUtf8(script)).captured(1);
                return true;
            });
            report(m_active);
        }

        Behaviour m_behaviour;
        const QString m_name;
        QString m_file;
        QVariantList m_active{QStringLiteral("none"), QString(), QString(), QStringLiteral("false"), QStringLiteral("false"),
                              QStringLiteral("0"), QStringLiteral("false")};
        mutable std::mutex m_mutex;
    };

    template <class Action>
    void inThread(Action action)
    {
        QMetaObject::invokeMethod(m_scripting, action, Qt::BlockingQueuedConnection);
    }

    static inline std::atomic<int> s_count = 0;
    const QString m_name;
    QThread m_thread;
    Scripting* const m_scripting;

public:
    QStringList calls() const { return m_scripting->under([&] { return m_scripting->calls; }); }
    QByteArray script() const { return m_scripting->under([&] { return m_scripting->script; }); }
    QFile::Permissions permissions() const { return m_scripting->under([&] { return m_scripting->permissions; }); }
    QString receiver() const { return m_scripting->under([&] { return m_scripting->receiver; }); }
};

} // namespace clip::test
