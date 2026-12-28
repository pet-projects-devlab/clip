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
    }
    return {};
}

QString commandOf(Function function)
{
    switch (function) {
    case Function::Quick: return QStringLiteral("clip --quick");
    case Function::History: return QStringLiteral("clip");
    case Function::Plain: return QStringLiteral("clip --paste-plain");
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
    if (function == Function::Plain)
        return {};
    return QKeySequence(Qt::CTRL | Qt::ALT | (function == Function::Quick ? Qt::Key_V : Qt::Key_H));
}

std::unique_ptr<Hotkeys> Hotkeys::forDesktop(const Wording& wording, GnomeDesktop* gnome)
{
    if (gnome)
        return makeGnomeHotkeys(*gnome);
    if (qgetenv("XDG_CURRENT_DESKTOP").split(':').contains("KDE"))
        return makePlasmaHotkeys(wording);
    if (QGuiApplication::platformName() == u"xcb")
        return makeX11Hotkeys();
    return std::make_unique<NoHotkeys>();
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
