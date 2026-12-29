#include "hotkeys.hpp"

#include <QGuiApplication>

namespace clip::app {

namespace {

class NoHotkeys : public Hotkeys {
public:
    Kind kind() const override { return Kind::None; }
    HotkeyState state(Function) const override { return {}; }
};

QString nameOf(Function function, const Wording& wording)
{
    switch (function) {
    case Function::Quick: return wording(text::quickPaste);
    case Function::History: return wording(text::wholeHistory);
    case Function::Plain: return wording(text::pastePlain);
    case Function::Pause: return wording(text::pauseOrResume);
    }
    return {};
}

QString commandOf(Function function)
{
    switch (function) {
    case Function::Quick: return QStringLiteral("clip --quick");
    case Function::History: return QStringLiteral("clip");
    case Function::Plain: return QStringLiteral("clip --paste-plain");
    case Function::Pause: break;
    }
    return {};
}

} // namespace

QString takenText(const Hotkeys& hotkeys, const Wording& wording)
{
    QStringList sentences;
    for (const Function function : {Function::Quick, Function::History}) {
        const HotkeyState state = hotkeys.state(function);
        if (!state.isTaken)
            continue;
        const QString keys = defaultHotkey(function).toString(QKeySequence::NativeText);
        sentences << (state.owner.isEmpty()
                          ? wording(text::hotkeyTaken, keys, nameOf(function, wording), commandOf(function))
                          : wording(text::hotkeyTakenBy, keys, nameOf(function, wording), state.owner, commandOf(function)));
    }
    return sentences.join(u'\n');
}

QString menuText(const Hotkeys& hotkeys, Function function, const Wording& wording)
{
    const QKeySequence keys = hotkeys.state(function).works;
    return wording(text::hotkeyOf, nameOf(function, wording), keys.isEmpty() ? wording(text::notSet) : keys.toString(QKeySequence::NativeText));
}

QString readyText(const Hotkeys& hotkeys, const Wording& wording)
{
    const auto keysOf = [&](Function function) { return hotkeys.state(function).works.toString(QKeySequence::NativeText); };
    const QString quick = keysOf(Function::Quick), history = keysOf(Function::History);
    if (quick.isEmpty())
        return history.isEmpty() ? QString() : wording(text::historyReady, history);
    return history.isEmpty() ? wording(text::quickReady, quick) : wording(text::hotkeysReady, quick, history);
}

QString helpText(Function function, const Wording& wording)
{
    return wording(function == Function::Plain ? text::plainByHand : text::hotkeyByHand, commandOf(function));
}

QKeySequence defaultHotkey(Function function)
{
    switch (function) {
    case Function::Quick: return QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_V);
    case Function::History: return QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_H);
    case Function::Plain:
    case Function::Pause: break;
    }
    return {};
}

std::unique_ptr<Hotkeys> Hotkeys::forDesktop(const Wording& wording, GnomeDesktop* gnome, Settings& settings)
{
    if (gnome)
        return makeGnomeHotkeys(*gnome, settings);
    if (qgetenv("XDG_CURRENT_DESKTOP").split(':').contains("KDE"))
        return makePlasmaHotkeys(wording);
    if (QGuiApplication::platformName() == u"xcb")
        return makeX11Hotkeys(settings);
    return std::make_unique<NoHotkeys>();
}

void Hotkeys::apply(const Combinations& whole, Answered answered)
{
    Refusals refused;
    for (const auto& [function, keys] : whole.asKeyValueRange())
        refused[function] = {};
    answered(refused);
}

void Hotkeys::change(const Combinations& wanted, Answered answered)
{
    m_changes.enqueue({.wanted = wanted, .answered = std::move(answered)});
    if (!m_isChanging)
        beginNextChange();
}

void Hotkeys::beginNextChange()
{
    m_isChanging = !m_changes.isEmpty();
    if (!m_isChanging)
        return;
    Change& change = m_changes.head();
    for (const Function function : functions())
        change.before[function] = state(function).wanted;
    change.wanted.removeIf([&](Combinations::iterator one) { return !change.before.contains(one.key()); });
    tryChange();
}

void Hotkeys::tryChange()
{
    Change& change = m_changes.head();
    const auto isOpen = [&](Function function) { return change.wanted.contains(function) && !change.refused.contains(function); };
    Combinations next = change.before;
    for (const auto& [function, keys] : change.wanted.asKeyValueRange()) {
        if (isOpen(function))
            next[function] = keys;
    }
    // Two functions never get the same: the one that is not changed keeps it, else the first one. Who goes back to what it had
    // can take it from another change.
    const auto holderOf = [&](Function function) -> std::optional<Function> {
        for (const auto& [other, keys] : next.asKeyValueRange()) {
            if (other != function && !keys.isEmpty() && keys == next.value(function) && (!isOpen(other) || other < function))
                return other;
        }
        return std::nullopt;
    };
    for (bool isSettled = false; !isSettled;) {
        isSettled = true;
        for (const Function function : change.wanted.keys()) {
            const auto holder = isOpen(function) ? holderOf(function) : std::nullopt;
            if (!holder)
                continue;
            change.refused[function] = {.isTaken = true, .holder = holder};
            next[function] = change.before.value(function);
            isSettled = false;
        }
    }
    apply(next, [this](const Refusals& refusals) {
        Change& change = m_changes.head();
        bool isDone = true;
        for (const auto& [function, refused] : refusals.asKeyValueRange()) {
            if (!change.wanted.contains(function) || change.refused.contains(function))
                continue; // has not been changed; what has become of it is in its state
            change.refused[function] = refused;
            isDone = false;
        }
        if (!isDone) {
            tryChange();
            return;
        }
        const Change done = m_changes.dequeue();
        Combinations got = done.wanted;
        got.removeIf([&](Combinations::iterator one) { return done.refused.contains(one.key()); });
        if (!got.isEmpty())
            keep(got);
        emit changed();
        done.answered(done.refused);
        beginNextChange();
    });
}

bool mayAskForHotkey(HotkeyNote note, bool hasOtherOwner)
{
    return note == HotkeyNote::Works || !hasOtherOwner;
}

HotkeyMeaning meaningOf(HotkeyNote note, const QKeySequence& given, const QKeySequence& wanted, bool hasOtherOwner)
{
    if (!given.isEmpty()) {
        // Plasma 6.8 says that Clip has it too, but the key goes to the one that was first.
        const bool isShared = given == wanted && hasOtherOwner && note != HotkeyNote::Works;
        return isShared ? HotkeyMeaning::Taken : HotkeyMeaning::Works;
    }
    if (note == HotkeyNote::Works)
        return HotkeyMeaning::Removed;
    return hasOtherOwner ? HotkeyMeaning::Taken : HotkeyMeaning::Free;
}

} // namespace clip::app
