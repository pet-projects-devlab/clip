#include "hotkeys.hpp"

#include <KGlobalAccel>
#include <KGlobalShortcutInfo>

#include <QAction>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusServiceWatcher>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>

#include <array>

namespace clip::app {

namespace {

const QString serviceName = QStringLiteral("org.kde.kglobalaccel");
const QString component = QStringLiteral("org.clip.Clip"); // the settings look up its icon by this name
const QString earlierComponent = QStringLiteral("clip");

class PlasmaHotkeys : public Hotkeys {
public:
    explicit PlasmaHotkeys(const Wording& wording)
        : m_parts{Part{Function::Quick, QStringLiteral("hotkeys/quick")}, Part{Function::History, QStringLiteral("hotkeys/history")},
                  Part{Function::Plain, {}}},
          m_watcher(serviceName, QDBusConnection::sessionBus(), QDBusServiceWatcher::WatchForRegistration),
          m_settings(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QStringLiteral("/clip/clip.conf"), QSettings::IniFormat)
    {
        const auto prepare = [&](Part& part, const QString& name, const Text& text) {
            part.action.setObjectName(name);
            part.action.setText(wording(text));
            part.action.setProperty("componentName", component);
            part.action.setProperty("componentDisplayName", QStringLiteral("Clip"));
        };
        prepare(m_parts[0], QStringLiteral("quick-paste"), text::quickPaste);
        prepare(m_parts[1], QStringLiteral("history"), text::wholeHistory);
        prepare(m_parts[2], QStringLiteral("paste-plain"), text::pastePlain);

        // KGlobalAccel waits for the service at every call, so it is not touched before the service has answered.
        connect(&m_watcher, &QDBusServiceWatcher::serviceRegistered, this, [this] { ask(); });
        m_askAgain.setInterval(10'000);
        connect(&m_askAgain, &QTimer::timeout, this, [this] {
            if (++m_tries >= 6)
                m_askAgain.stop();
            ask();
        });
        m_askAgain.start();
        ask();
    }

    Kind kind() const override { return Kind::Plasma; }
    HotkeyState state(Function function) const override { return m_parts[static_cast<std::size_t>(function)].state; }

private:
    struct Part {
        Function function;
        QString key; // in the settings; empty if nothing is remembered
        QAction action{};
        HotkeyState state{};
    };

    void ask()
    {
        if (m_isRegistered || m_isAsked)
            return;
        m_isAsked = true;
        const QDBusMessage ping = QDBusMessage::createMethodCall(serviceName, QStringLiteral("/kglobalaccel"),
                                                                 QStringLiteral("org.freedesktop.DBus.Peer"), QStringLiteral("Ping"));
        auto* answer = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(ping, 2'000), this);
        connect(answer, &QDBusPendingCallWatcher::finished, this, [this, answer] {
            answer->deleteLater();
            m_isAsked = false;
            if (!answer->isError())
                registerAll();
        });
    }

    void registerAll()
    {
        m_isRegistered = true;
        m_askAgain.stop();
        KGlobalAccel* plasma = KGlobalAccel::self();
        // Else its combinations would count as those of another program. What Clip has noted is about them.
        if (KGlobalAccel::cleanComponent(earlierComponent)) {
            for (const Part& part : m_parts) {
                if (!part.key.isEmpty())
                    m_settings.remove(part.key);
            }
        }
        connect(plasma, &KGlobalAccel::globalShortcutActiveChanged, this, [this](QAction* action, bool isActive) {
            for (const Part& part : m_parts) {
                if (action == &part.action && isActive)
                    emit pressed(part.function);
            }
        });
        for (Part& part : m_parts)
            registerOne(part);
        connect(plasma, &KGlobalAccel::globalShortcutChanged, this, [this](QAction* action, const QKeySequence& keys) {
            for (Part& part : m_parts) {
                if (action != &part.action)
                    continue;
                part.state = {keys, false, {}}; // the user has chosen it, or removed it
                note(part, HotkeyNote::Works);
                emit changed();
            }
        });
        emit changed();
    }

    void registerOne(Part& part)
    {
        KGlobalAccel* plasma = KGlobalAccel::self();
        const QKeySequence wanted = defaultHotkey(part.function);
        if (wanted.isEmpty()) { // whatever the user has set
            plasma->setDefaultShortcut(&part.action, {});
            plasma->setShortcut(&part.action, {});
            part.state = {plasma->shortcut(&part.action).value(0), false, {}};
            return;
        }
        const HotkeyNote before = noteOf(part);
        const auto owner = [&]() -> std::optional<QString> {
            for (const KGlobalShortcutInfo& other : KGlobalAccel::globalShortcutsByKey(wanted)) {
                if (other.componentUniqueName() != component)
                    return other.componentFriendlyName();
            }
            return std::nullopt;
        };
        const auto given = [&] { return plasma->shortcut(&part.action).value(0); };

        plasma->setDefaultShortcut(&part.action, {wanted});
        std::optional<QString> other = owner(); // asked before registering
        plasma->setShortcut(&part.action, mayAskForHotkey(before, other.has_value()) ? QList{wanted} : QList<QKeySequence>());
        HotkeyMeaning meaning = meaningOf(before, given(), wanted, other.has_value());
        if (meaning == HotkeyMeaning::Free) {
            plasma->setShortcut(&part.action, {wanted}, KGlobalAccel::NoAutoloading);
            other = owner();
            meaning = meaningOf(before, given(), wanted, other.has_value());
        }
        switch (meaning) {
        case HotkeyMeaning::Works:
            part.state = {given(), false, {}};
            note(part, HotkeyNote::Works);
            break;
        case HotkeyMeaning::Taken:
            part.state = {{}, true, other.value_or(QString())};
            note(part, HotkeyNote::Taken);
            break;
        case HotkeyMeaning::Free:
        case HotkeyMeaning::Removed:
            part.state = {};
        }
    }

    HotkeyNote noteOf(const Part& part) const
    {
        const QString word = m_settings.value(part.key).toString();
        return word == u"works" ? HotkeyNote::Works : word == u"taken" ? HotkeyNote::Taken : HotkeyNote::Never;
    }
    void note(const Part& part, HotkeyNote note)
    {
        if (part.key.isEmpty())
            return;
        m_settings.setValue(part.key, note == HotkeyNote::Works ? QStringLiteral("works") : QStringLiteral("taken"));
    }

    std::array<Part, 3> m_parts; // in the order of Function
    QDBusServiceWatcher m_watcher;
    QSettings m_settings;
    QTimer m_askAgain;
    int m_tries = 0;
    bool m_isAsked = false;
    bool m_isRegistered = false;
};

} // namespace

std::unique_ptr<Hotkeys> makePlasmaHotkeys(const Wording& wording)
{
    return std::make_unique<PlasmaHotkeys>(wording);
}

} // namespace clip::app
