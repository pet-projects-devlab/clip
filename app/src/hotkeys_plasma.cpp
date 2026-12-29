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

#include <algorithm>
#include <array>
#include <utility>

namespace clip::app {

namespace {

const QString serviceName = QStringLiteral("org.kde.kglobalaccel");
const QString component = QStringLiteral("org.clip.Clip"); // the settings look up its icon by this name
const QString earlierComponent = QStringLiteral("clip");

class PlasmaHotkeys : public Hotkeys {
public:
    PlasmaHotkeys(const Wording& wording, OwnersOf owners)
        : m_parts{Part{Function::Quick, QStringLiteral("hotkeys/quick")}, Part{Function::History, QStringLiteral("hotkeys/history")},
                  Part{Function::Plain, {}}, Part{Function::Pause, {}}},
          m_owners(std::move(owners)),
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
        prepare(m_parts[3], QStringLiteral("pause-recording"), text::pauseOrResume);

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
    bool canBeSet() const override { return m_isRegistered; }

    // Another program may have got one of them since, and Plasma does not tell.
    void askAgain() override
    {
        if (m_isRegistered)
            ifAnswering([this](bool isAnswering) {
                bool isChanged = false;
                for (Part& part : m_parts) {
                    if (!isAnswering || part.state.works.isEmpty())
                        continue;
                    const HotkeyState now = working(part.state.works);
                    isChanged = isChanged || now != part.state;
                    part.state = now;
                }
                if (isChanged)
                    emit changed();
            });
    }

protected:
    void apply(const Combinations& whole, Answered answered) override
    {
        QList<Part*> parts; // looked for now: what the user changes in Plasma's settings before the answer is not touched
        for (Part& part : m_parts) {
            if (part.state.isTaken || part.state.works != whole.value(part.function))
                parts << &part;
        }
        if (parts.isEmpty()) {
            answered({});
            return;
        }
        ifAnswering([this, whole, parts, answered = std::move(answered)](bool isAnswering) {
            if (isAnswering && m_isRegistered) {
                answered(give(parts, whole));
                return;
            }
            Refusals refused;
            for (const Part* part : parts)
                refused[part->function] = {};
            answered(refused);
        });
    }

private:
    struct Part {
        Function function;
        QString key; // in the settings; empty if nothing is remembered
        QAction action{};
        HotkeyState state{};
    };

    // KGlobalAccel waits for the service at every call, up to 25 seconds, so nothing is done before it has answered. A ping
    // would not do: D-Bus answers it in a thread of its own, also while KWin hangs. This is answered by the thread that does the work.
    void ifAnswering(std::function<void(bool)> then)
    {
        const QDBusMessage question = QDBusMessage::createMethodCall(serviceName, QStringLiteral("/kglobalaccel"),
                                                                     QStringLiteral("org.freedesktop.DBus.Introspectable"), QStringLiteral("Introspect"));
        auto* answer = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(question, 2'000), this);
        connect(answer, &QDBusPendingCallWatcher::finished, this, [then = std::move(then), answer] {
            answer->deleteLater();
            then(!answer->isError());
        });
    }

    void ask()
    {
        if (m_isRegistered || m_isAsked)
            return;
        m_isAsked = true;
        ifAnswering([this](bool isAnswering) {
            m_isAsked = false;
            if (isAnswering)
                registerAll();
        });
    }

    std::optional<HotkeyOwner> otherOwner(const QKeySequence& keys) const
    {
        for (const HotkeyOwner& owner : m_owners(keys)) {
            if (owner.component != component)
                return owner;
        }
        return std::nullopt;
    }
    HotkeyState working(const QKeySequence& keys) const
    {
        const HotkeyOwner other = keys.isEmpty() ? HotkeyOwner() : otherOwner(keys).value_or(HotkeyOwner());
        return {.works = keys, .owner = other.name, .wanted = keys, .ownerFunction = other.function};
    }

    // All of them or, if one that is to be changed is taken, none.
    Refusals give(QList<Part*> parts, const Combinations& whole)
    {
        Refusals refused;
        bool isChangeRefused = false;
        // Asked first, because Plasma 6.8 gives a combination to several programs, and what works has to stay until the new one is free.
        parts.removeIf([&](Part* part) {
            const QKeySequence keys = whole.value(part->function);
            const auto other = keys.isEmpty() ? std::nullopt : otherOwner(keys);
            if (!other)
                return false;
            refused[part->function] = {.isTaken = true, .owner = other->name, .ownerFunction = other->function};
            if (part->state.isTaken && part->state.wanted == keys) // as before, perhaps by somebody else
                part->state = {.isTaken = true, .owner = other->name, .wanted = keys, .ownerFunction = other->function};
            else
                isChangeRefused = true;
            return true;
        });
        if (isChangeRefused)
            return refused;

        KGlobalAccel* plasma = KGlobalAccel::self();
        const auto set = [&](Part* part, const QKeySequence& keys) {
            plasma->setShortcut(&part->action, keys.isEmpty() ? QList<QKeySequence>() : QList{keys}, KGlobalAccel::NoAutoloading);
            return keys.isEmpty() || plasma->shortcut(&part->action).value(0) == keys;
        };
        m_isGiving = true; // what KGlobalAccel tells now is not from the user
        // Two functions can exchange theirs, so first all of them give up what they have.
        for (Part* part : parts) {
            if (!part->state.works.isEmpty())
                set(part, {});
        }
        QList<Part*> failed;
        for (Part* part : parts) {
            const QKeySequence keys = whole.value(part->function);
            if (!set(part, keys)) {
                failed << part;
                continue;
            }
            part->state = {.works = keys, .wanted = keys};
            note(*part, HotkeyNote::Works); // also without one: the user wants none
        }
        for (Part* part : failed) {
            refused[part->function] = {};
            const QKeySequence before = part->state.works;
            const bool isGone = std::ranges::any_of(m_parts, [&](const Part& one) { return &one != part && one.state.works == before; });
            if (!before.isEmpty() && (isGone || !set(part, before)))
                part->state.works = {}; // the next change brings it back
        }
        m_isGiving = false;
        return refused;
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
                if (action != &part.action || m_isGiving)
                    continue;
                part.state = working(keys); // the user has chosen it, or removed it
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
            part.state = working(plasma->shortcut(&part.action).value(0));
            return;
        }
        const HotkeyNote before = noteOf(part);
        const auto given = [&] { return plasma->shortcut(&part.action).value(0); };

        plasma->setDefaultShortcut(&part.action, {wanted});
        std::optional<HotkeyOwner> other = otherOwner(wanted); // asked before registering
        plasma->setShortcut(&part.action, mayAskForHotkey(before, other.has_value()) ? QList{wanted} : QList<QKeySequence>());
        HotkeyMeaning meaning = meaningOf(before, given(), wanted, other.has_value());
        if (meaning == HotkeyMeaning::Free) {
            plasma->setShortcut(&part.action, {wanted}, KGlobalAccel::NoAutoloading);
            other = otherOwner(wanted);
            meaning = meaningOf(before, given(), wanted, other.has_value());
        }
        switch (meaning) {
        case HotkeyMeaning::Works:
            part.state = working(given());
            note(part, HotkeyNote::Works);
            break;
        case HotkeyMeaning::Taken:
            part.state = {.isTaken = true, .owner = other ? other->name : QString(), .wanted = wanted, .ownerFunction = other ? other->function : QString()};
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

    std::array<Part, 4> m_parts; // in the order of Function
    const OwnersOf m_owners;
    QDBusServiceWatcher m_watcher;
    QSettings m_settings;
    QTimer m_askAgain;
    int m_tries = 0;
    bool m_isAsked = false;
    bool m_isRegistered = false;
    bool m_isGiving = false;
};

} // namespace

QList<HotkeyOwner> ownersInPlasma(const QKeySequence& keys)
{
    QList<HotkeyOwner> result;
    for (const KGlobalShortcutInfo& owner : KGlobalAccel::globalShortcutsByKey(keys))
        result << HotkeyOwner{owner.componentUniqueName(), owner.componentFriendlyName(), owner.friendlyName()};
    return result;
}

std::unique_ptr<Hotkeys> makePlasmaHotkeys(const Wording& wording, OwnersOf owners)
{
    return std::make_unique<PlasmaHotkeys>(wording, std::move(owners));
}

} // namespace clip::app
