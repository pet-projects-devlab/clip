#include "hotkeys.hpp"

#include <QGuiApplication>

namespace clip::app {

namespace {

class NoHotkeys : public Hotkeys {
public:
    Kind kind() const override { return Kind::None; }
    HotkeyState state(Function) const override { return {}; }
};

} // namespace

QKeySequence defaultHotkey(Function function)
{
    return QKeySequence(Qt::CTRL | Qt::ALT | (function == Function::Quick ? Qt::Key_V : Qt::Key_H));
}

std::unique_ptr<Hotkeys> Hotkeys::forDesktop(const Wording& wording)
{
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
