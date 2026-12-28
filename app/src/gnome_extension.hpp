#pragma once

#include "process.hpp"

#include <QDBusConnection>
#include <QObject>
#include <QTimer>
#include <QVariantMap>

#include <functional>
#include <optional>

class QDBusMessage;

namespace clip::app {

// Finds out from GNOME Shell why Clip's extension does not report to the recorder, and turns it on when the user asks for it.
class GnomeExtension : public QObject {
    Q_OBJECT
public:
    enum class Trouble { Missing, New, Off, AllOff, Version, Error, Updated, OwnCopy };
    struct Reason {
        Trouble trouble = Trouble::Error;
        QString detail = {}; // Version: that of GNOME; Error: what GNOME Shell says about it; OwnCopy: its folder
        bool operator==(const Reason&) const = default;
    };
    struct Times {
        int holdMs = handover::timeFor("hold", 3'000);        // until a reason counts
        int silenceMs = handover::timeFor("silence", 10'000); // until nothing to explain it is an error too
        int askMs = 5'000;
    };

    GnomeExtension(const Times& times, const QDBusConnection& bus, QObject* parent = nullptr);

    // The code in the recorder's handover::State; empty while it has the extension.
    void setCode(const QString& code);
    bool isMissed() const { return !m_code.isEmpty(); }
    // While the extension is missed: none if it is only starting, or stopped for the lock screen.
    const std::optional<Reason>& reason() const { return m_reason; }

    void turnOn();

    // The folder of the copy in the user's data folder, for a message. GNOME loads it instead of the installed one, so it is
    // empty if there is not another one of the system. The home folder is shown as ~.
    static QString ownCopy();

signals:
    void changed();

private slots:
    void ask();

private:
    struct Judgement {
        bool isExplained = false; // else it is an error if it goes on
        std::optional<Reason> reason = {};
    };

    void askShell(const QDBusMessage& question, const std::function<void(const QVariantMap&)>& answered);
    void judge(const std::optional<QVariantMap>& info);
    Judgement judgementOf(const QVariantMap& info) const;
    void setCandidate(const std::optional<Reason>& reason);
    std::optional<Reason> shownReason() const;

    QDBusConnection m_bus;
    QString m_code;
    bool m_isAsking = false;
    bool m_asksAgain = false;
    QVariantMap m_properties;
    QTimer m_poll;
    QTimer m_silence;
    QTimer m_hold;
    std::optional<Reason> m_candidate;
    std::optional<Reason> m_reason;
};

} // namespace clip::app
