#pragma once

#include "service_fixture.hpp"

#include <QDBusConnection>
#include <QDBusContext>
#include <QDBusMessage>
#include <QObject>
#include <QVariantMap>

namespace clip::test {

// A connection of its own to the bus of this session, with a name.
class PlayedService {
public:
    explicit PlayedService(const QString& name) : m_name(name), m_bus(QDBusConnection::connectToBus(QDBusConnection::SessionBus, freeName()))
    {
        REQUIRE(m_bus.isConnected());
    }
    ~PlayedService()
    {
        m_bus.unregisterService(m_name);
        QDBusConnection::disconnectFromBus(m_bus.name());
    }
    void offer(const QString& path, QObject* object)
    {
        REQUIRE(m_bus.registerObject(path, object, QDBusConnection::ExportAllContents));
        REQUIRE(m_bus.registerService(m_name));
    }
    QDBusConnection& bus() { return m_bus; }

private:
    static QString freeName()
    {
        static int count = 0;
        return QStringLiteral("played-service-%1").arg(++count);
    }
    const QString m_name;
    QDBusConnection m_bus;
};

// What GNOME Shell says about its extensions.
class PlayedGnome : public QObject, protected QDBusContext {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.gnome.Shell.Extensions")
    Q_PROPERTY(QString ShellVersion MEMBER version)
    Q_PROPERTY(bool UserExtensionsEnabled MEMBER areAllOn)
public:
    enum State { Active = 1, Inactive = 2, Error = 3, OutOfDate = 4, Initialised = 6, Deactivating = 7, Activating = 8 };

    PlayedGnome() { m_service.offer("/org/gnome/Shell", this); }

    void set(State state, bool isEnabled, const QString& error = {})
    {
        info = {{"uuid", "clip@devlab.by"}, {"state", static_cast<double>(state)}, {"enabled", isEnabled}, {"error", error}};
    }
    void tellState() { emit ExtensionStateChanged("clip@devlab.by", info); }
    void tellProperty()
    {
        QDBusMessage signal = QDBusMessage::createSignal("/org/gnome/Shell", "org.freedesktop.DBus.Properties", "PropertiesChanged");
        signal << "org.gnome.Shell.Extensions" << QVariantMap{{"UserExtensionsEnabled", areAllOn}} << QStringList();
        REQUIRE(m_service.bus().send(signal));
    }

    QVariantMap info; // empty for an extension that the Shell does not know
    QString version = QStringLiteral("48.7");
    bool areAllOn = true;
    bool isSilent = false;
    QStringList turnedOn;

public slots:
    QVariantMap GetExtensionInfo(const QString& uuid)
    {
        if (isSilent)
            setDelayedReply(true);
        return uuid == u"clip@devlab.by" ? info : QVariantMap();
    }
    bool EnableExtension(const QString& uuid)
    {
        turnedOn << uuid;
        set(Active, true);
        tellState();
        return true;
    }

signals:
    void ExtensionStateChanged(const QString& uuid, const QVariantMap& info);

private:
    PlayedService m_service{QStringLiteral("org.gnome.Shell")};
};

class PlayedNotifications : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.Notifications")
public:
    struct Told {
        QString title, text;
        QStringList actions;
        QVariantMap hints;
        uint replaced = 0; // the number of an earlier one
    };

    PlayedNotifications() { m_service.offer("/org/freedesktop/Notifications", this); }

    // The user clicks on the newest one.
    void choose(const QString& token)
    {
        const auto id = static_cast<uint>(told.size());
        emit ActivationToken(id, token);
        emit ActionInvoked(id, "default");
    }

    QList<Told> told;
    QList<uint> withdrawn;

public slots:
    void CloseNotification(uint id) { withdrawn << id; }
    uint Notify(const QString&, uint replaced, const QString&, const QString& title, const QString& text, const QStringList& actions,
                const QVariantMap& hints, int)
    {
        told << Told{title, text, actions, hints, replaced};
        return static_cast<uint>(told.size());
    }

signals:
    void ActionInvoked(uint id, const QString& action);
    void ActivationToken(uint id, const QString& token);

private:
    PlayedService m_service{QStringLiteral("org.freedesktop.Notifications")};
};

} // namespace clip::test
