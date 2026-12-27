#pragma once

#include "active_programs.hpp"
#include "clipboard_source.hpp"
#include "handover.hpp"

#include <QDBusConnection>
#include <QDBusContext>
#include <QDBusServer>
#include <QObject>
#include <QVariantList>

namespace clip::recorder {

// The clipboard of GNOME on Wayland, as Clip's extension inside GNOME Shell tells and passes it on. The two talk over a
// private socket; on the session bus there is only a name, so that the extension knows when to connect.
class ExtensionSource : public QObject, public ClipboardSource, protected QDBusContext {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.clip.Recorder1")
public:
    struct Times {
        int silenceMs = 5'000; // without data
        int reserveMs = 500;   // before the end of a reading, so that it ends here and not by the watchdog
    };
    // Changes only if recording between an older and a newer side would break. New methods do not change it.
    static constexpr uint interfaceNumber = 1;

    ExtensionSource() : ExtensionSource(Times()) {}
    explicit ExtensionSource(const Times& times, const QDBusConnection& bus = QDBusConnection::sessionBus());
    ~ExtensionSource() override;

    // Whether this session is one of GNOME. To be asked only where nothing else can watch the clipboard.
    static bool isSupported();

    const handover::State& state() const { return m_state; }

    Offer offer() override { return {Outcome::Complete, m_names}; }
    Content read(const QByteArray& name, qint64 maxBytes, QDeadlineTimer deadline) override;

    enum class Answer {
        Done,
        NotUntilNextLogin, // the extension that is loaded is older and does not know it
        Failed
    };
    // Any other method of the extension. `answered` comes later, in this thread.
    void call(const QString& method, const QVariantList& values, std::function<void(Answer, const QVariantList&)> answered);

    // Calls `done` when everything copied until now has been reported. Not during a reading: it would end.
    void afterWaitingReports(std::function<void()> done);

    // What the extension calls.
    Q_SCRIPTABLE uint Hello(uint number, const QString& version);
    Q_SCRIPTABLE void Changed(uint changes, bool present, bool refill, const QStringList& formats, const QString& programId,
                              const QString& programName, const QStringList& recentIds);

signals:
    void stateChanged(const clip::handover::State& state);

private slots:
    void connectionEnded(); // one of them

private:
    void take(const QDBusConnection& connection);
    void setState(handover::RecorderState state, const QString& reason);
    void deliver();
    std::optional<Program> programOf(const QString& id, const QString& name);

    const Times m_times;
    const QDBusConnection m_bus;
    WindowKinds m_kinds;
    QDBusServer m_server;
    QList<QDBusConnection> m_open; // also of those that have not said Hello
    std::optional<QDBusConnection> m_connection; // that has said it last
    handover::State m_state;
    QList<QByteArray> m_names;
    std::optional<Change> m_undelivered;
};

} // namespace clip::recorder
