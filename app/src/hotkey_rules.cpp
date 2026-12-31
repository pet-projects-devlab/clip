#include "hotkey_rules.hpp"

#include <QHash>

#include <algorithm>
#include <iterator>
#include <string_view>

namespace clip::app {

namespace {

constexpr Qt::KeyboardModifiers usable = Qt::MetaModifier | Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier;

const QHash<int, QString>& signs() // and their names in xkb
{
    static const QHash<int, QString> names{
        {Qt::Key_QuoteLeft, "grave"},     {Qt::Key_Minus, "minus"},     {Qt::Key_Equal, "equal"},      {Qt::Key_BracketLeft, "bracketleft"},
        {Qt::Key_BracketRight, "bracketright"}, {Qt::Key_Backslash, "backslash"}, {Qt::Key_Semicolon, "semicolon"}, {Qt::Key_Apostrophe, "apostrophe"},
        {Qt::Key_Comma, "comma"},         {Qt::Key_Period, "period"},   {Qt::Key_Slash, "slash"}};
    return names;
}

// Those of the block between the letters and the number pad.
struct NavigationKey { int key; quint32 place; const char* name; }; // as xkb calls it
constexpr NavigationKey navigationKeys[]{{Qt::Key_Insert, 118, "Insert"}, {Qt::Key_Delete, 119, "Delete"}, {Qt::Key_Home, 110, "Home"},
                                         {Qt::Key_End, 115, "End"},       {Qt::Key_PageUp, 112, "Page_Up"}, {Qt::Key_PageDown, 117, "Page_Down"}};
const NavigationKey* navigationKey(int key)
{
    const auto* found = std::ranges::find(navigationKeys, key, &NavigationKey::key);
    return found == std::end(navigationKeys) ? nullptr : found;
}

bool isLetter(int key) { return key >= Qt::Key_A && key <= Qt::Key_Z; }
bool isDigitOrSign(int key) { return (key >= Qt::Key_0 && key <= Qt::Key_9) || signs().contains(key); }
bool isFunctionKey(int key) { return key >= Qt::Key_F1 && key <= Qt::Key_F12; }

constexpr quint32 slashPlace = 61;

// What stands at this place of the English keyboard.
std::optional<int> englishKeyAt(quint32 scanCode)
{
    struct Row { quint32 first; std::string_view keys; };
    static constexpr Row rows[]{{10, "1234567890-="}, {24, "QWERTYUIOP[]"}, {38, "ASDFGHJKL;'`"}, {51, "\\ZXCVBNM,./"}};
    for (const Row& row : rows) {
        if (scanCode >= row.first && scanCode < row.first + row.keys.size())
            return row.keys[scanCode - row.first];
    }
    return {};
}

} // namespace

QKeySequence meantBy(const Stroke& stroke)
{
    const bool isOnNumberPad = stroke.modifiers & Qt::KeypadModifier;
    // The Russian layout has the point where the English one has the slash. As a point it would be another key there.
    const bool isRussianPoint = stroke.key == Qt::Key_Period && stroke.scanCode == slashPlace;
    int key = stroke.key;
    if (!isFunctionKey(key) && !isLetter(key) && (!isDigitOrSign(key) || isRussianPoint) && !isOnNumberPad)
        key = englishKeyAt(stroke.scanCode).value_or(key);
    return QKeyCombination(stroke.modifiers, Qt::Key(key));
}

quint32 usualPlaceOf(int key)
{
    if (isFunctionKey(key))
        return static_cast<quint32>(key <= Qt::Key_F10 ? 67 + (key - Qt::Key_F1) : 95 + (key - Qt::Key_F11));
    if (const NavigationKey* navigation = navigationKey(key))
        return navigation->place;
    for (quint32 place = 10; place <= slashPlace; ++place) {
        if (englishKeyAt(place) == key)
            return place;
    }
    return 0;
}

std::variant<QKeySequence, Refusal> hotkeyOf(const Stroke& stroke)
{
    const QKeySequence keys = meantBy(stroke);
    if (const auto refusal = refusalOf(keys))
        return *refusal;
    return keys;
}

std::optional<Refusal> refusalOf(const QKeySequence& keys)
{
    if (keys.count() != 1)
        return Refusal::WrongKey;
    const Qt::KeyboardModifiers held = keys[0].keyboardModifiers();
    const int key = keys[0].key();
    const bool isFunction = isFunctionKey(key), isNavigation = navigationKey(key);
    if (held & Qt::KeypadModifier)
        return Refusal::NumberPad;
    if ((held & ~usable) || !(isFunction || isNavigation || isLetter(key) || isDigitOrSign(key)))
        return Refusal::WrongKey;

    const bool win = held & Qt::MetaModifier, ctrl = held & Qt::ControlModifier, alt = held & Qt::AltModifier, shift = held & Qt::ShiftModifier;
    if (shift && (ctrl || alt))
        return Refusal::LayoutSwitch;
    if (isNavigation)
        return win && !(ctrl && alt) ? std::nullopt : std::optional(Refusal::NeedsWin); // Ctrl+Alt+Del belongs to the system
    if (ctrl && alt && isFunction)
        return Refusal::Console;
    if (win && shift && isDigitOrSign(key))
        return Refusal::ShiftNeedsLetter;
    if (win || (ctrl && alt) || ((ctrl || alt) && isFunction))
        return {};
    return ctrl || alt ? Refusal::UsedByPrograms : Refusal::NoModifier;
}

QString hotkeyText(const QKeySequence& keys)
{
    return keys.toString(QKeySequence::PortableText).replace(QLatin1String("Meta+"), QLatin1String("Win+"));
}

QString acceleratorOf(const QKeySequence& keys)
{
    if (const auto refusal = refusalOf(keys); refusal == Refusal::WrongKey || refusal == Refusal::NumberPad)
        return {};
    const Qt::KeyboardModifiers held = keys[0].keyboardModifiers();
    const int key = keys[0].key();
    QString result;
    for (const auto& [modifier, name] : {std::pair(Qt::MetaModifier, "<Super>"), {Qt::ControlModifier, "<Control>"}, {Qt::AltModifier, "<Alt>"},
                                         {Qt::ShiftModifier, "<Shift>"}}) {
        if (held & modifier)
            result += QLatin1String(name);
    }
    if (const NavigationKey* navigation = navigationKey(key))
        return result + QLatin1String(navigation->name);
    const QString name = QKeySequence(key).toString(QKeySequence::PortableText);
    return result + (isLetter(key) ? name.toLower() : signs().value(key, name));
}

QString refusalText(Refusal refusal, const QString& keys, const Wording& wording)
{
    switch (refusal) {
    case Refusal::NoModifier: return wording(text::hotkeyNeedsModifier);
    case Refusal::UsedByPrograms: return wording(text::hotkeyUsedByPrograms, keys);
    case Refusal::LayoutSwitch:
        return wording(text::hotkeySwitchesLayout, keys.contains(QLatin1String("Ctrl+")) ? QStringLiteral("Ctrl+Shift") : QStringLiteral("Alt+Shift"));
    case Refusal::Console: return wording(text::hotkeyOpensConsole, keys);
    case Refusal::WrongKey: return wording(text::hotkeyWrongKey);
    case Refusal::ShiftNeedsLetter: return wording(text::hotkeyShiftNeedsLetter);
    case Refusal::NeedsWin: return wording(text::hotkeyNeedsWin, keys.section(u'+', -1));
    case Refusal::NumberPad: return wording(text::hotkeyOnNumberPad);
    }
    Q_UNREACHABLE_RETURN({});
}

} // namespace clip::app
