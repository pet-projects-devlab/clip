#pragma once

#include <QDBusConnection>
#include <QString>

namespace clip::app {

// Notes in Clip's runtime folder that outlast this program, but not the login, whose identity is all that they hold.
class SessionNotes {
public:
    explicit SessionNotes(const QDBusConnection& bus) : m_bus(bus) {}

    void set(const QString& name, bool on) const;
    bool has(const QString& name) const;
    // The same, but in doubt it is not there.
    bool hasForSure(const QString& name) const;
    // What they hold. Empty if it is not known.
    QByteArray login() const;

private:
    QDBusConnection m_bus;
};

} // namespace clip::app
