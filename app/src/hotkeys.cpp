#include "hotkeys.hpp"
#include "hotkey_rules.hpp"

#include <QGuiApplication>

namespace clip::app {

namespace {

class NoHotkeys : public Hotkeys {
public:
    Kind kind() const override { return Kind::None; }
    HotkeyState state(Function) const override { return {}; }
};

} // namespace

QString nameOf(Function function, const Wording& wording)
{
    switch (function) {
    case Function::Quick: return wording(text::quickPaste);
    case Function::History: return wording(text::openWholeHistory);
    case Function::Plain: return wording(text::pastePlain);
    case Function::Pause: return wording(text::pauseOrResume);
    }
    Q_UNREACHABLE_RETURN({});
}

QString takenText(const Hotkeys& hotkeys, const Wording& wording)
{
    QStringList sentences;
    for (const Function function : hotkeys.functions()) {
        const HotkeyState state = hotkeys.state(function);
        if (!state.isTaken)
            continue;
        const QString keys = hotkeyText(state.wanted), name = nameOf(function, wording);
        if (state.holder)
            sentences << wording(text::hotkeyTakenByClip, keys, name, nameOf(*state.holder, wording));
        else if (state.owner.isEmpty())
            sentences << wording(text::hotkeyTaken, keys, name);
        else
            sentences << wording(text::hotkeyTakenBy, keys, name, state.owner);
    }
    return sentences.join(u'\n');
}

QString readyText(const Hotkeys& hotkeys, const Wording& wording)
{
    const auto keysOf = [&](Function function) { return hotkeyText(hotkeys.state(function).works); };
    const QString quick = keysOf(Function::Quick), history = keysOf(Function::History);
    if (quick.isEmpty())
        return history.isEmpty() ? QString() : wording(text::historyReady, history);
    return history.isEmpty() ? wording(text::quickReady, quick) : wording(text::hotkeysReady, quick, history);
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
    Combinations next;
    for (const Function function : change.before.keys()) {
        if (!change.wanted.contains(function))
            change.before[function] = state(function).wanted; // the user may have changed it elsewhere since
        next[function] = isOpen(function) ? change.wanted.value(function) : change.before.value(function);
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
