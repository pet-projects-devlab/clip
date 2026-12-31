#pragma once

#include "wording.hpp"

#include <QKeySequence>

#include <optional>
#include <variant>

// Which key combinations Clip takes for its hotkeys. Nothing here knows the desktop.
namespace clip::app {

// What a QKeyEvent says. The number of the key is that of xkb. Qt does not tell AltGr among the modifiers: it goes in as
// Qt::GroupSwitchModifier.
struct Stroke {
    Qt::KeyboardModifiers modifiers;
    int key;
    quint32 scanCode;
};

// Every reason is true on every computer.
enum class Refusal {
    NoModifier,
    UsedByPrograms, // as Ctrl+C
    LayoutSwitch,   // Ctrl+Shift and Alt+Shift switch the keyboard layout on many systems
    Console,
    WrongKey,
    ShiftNeedsLetter,
    NeedsWin, // Ins, Del, Home, End, PgUp, PgDown: programs and the system use them so
    NumberPad // with Num Lock on it has other keys
};

// The key as it is on the English keyboard if the layout has no Latin letter or sign there: Win+М is Win+V.
QKeySequence meantBy(const Stroke& stroke);
quint32 usualPlaceOf(int key); // of a key that the rules accept: its number on the English keyboard
std::variant<QKeySequence, Refusal> hotkeyOf(const Stroke& stroke);
std::optional<Refusal> refusalOf(const QKeySequence& keys); // a sequence of two is WrongKey

QString hotkeyText(const QKeySequence& keys);    // Win+Ctrl+Alt+Shift+V, in both languages
QString acceleratorOf(const QKeySequence& keys); // as GTK writes it: <Super><Control><Alt><Shift>v; empty for keys that the rules refuse
QString refusalText(Refusal refusal, const QString& keys, const Wording& wording); // `keys` as hotkeyText() writes them

} // namespace clip::app
