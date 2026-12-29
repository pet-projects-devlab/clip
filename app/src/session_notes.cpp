#include "session_notes.hpp"

#include "handover.hpp"

#include <QDBusConnectionInterface>
#include <QDBusReply>
#include <QFile>
#include <QFileInfo>

namespace clip::app {

namespace {

// There gnome-session withholds the number of the session from the programs it starts. But each login has a GNOME Shell of its own.
bool isGnomeOnWayland()
{
    return !qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY") && qgetenv("XDG_CURRENT_DESKTOP").split(':').contains("GNOME");
}

QString fileOf(const QString& name)
{
    return QFileInfo(handover::socketPath()).path() + u'/' + name;
}

} // namespace

QByteArray SessionNotes::login() const
{
    if (!isGnomeOnWayland())
        return qgetenv("XDG_SESSION_ID");
    const QDBusReply<uint> pid = m_bus.interface() ? m_bus.interface()->servicePid(QStringLiteral("org.gnome.Shell")) : QDBusReply<uint>();
    QFile file(QStringLiteral("/proc/%1/stat").arg(pid.value()));
    if (!pid.isValid() || !file.open(QIODevice::ReadOnly))
        return {};
    // The name of the program comes second, in brackets, and may contain anything. The start time is the 22nd field.
    const QByteArray stat = file.readAll();
    return QByteArray::number(pid.value()) + ' ' + stat.mid(stat.lastIndexOf(')') + 2).split(' ').value(19);
}

void SessionNotes::set(const QString& name, bool on) const
{
    QFile file(fileOf(name));
    if (!on)
        file.remove();
    else if (!file.open(QIODevice::WriteOnly) || file.write(login()) < 0)
        qWarning("clip: nothing can be noted for the next start: %s", qPrintable(file.errorString()));
}

bool SessionNotes::has(const QString& name) const
{
    QFile file(fileOf(name));
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const QByteArray now = login();
    if (file.readAll() == now)
        return true;
    if (now.isEmpty() && isGnomeOnWayland())
        return true; // rather a pause too many than a copy from a pause
    file.remove();
    return false;
}

bool SessionNotes::hasForSure(const QString& name) const
{
    QFile file(fileOf(name));
    const QByteArray now = login();
    return file.open(QIODevice::ReadOnly) && file.readAll() == now && !(now.isEmpty() && isGnomeOnWayland());
}

} // namespace clip::app
