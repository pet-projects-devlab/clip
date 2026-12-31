#include "hotkey_rules.hpp"
#include "printing.hpp"

using namespace clip::app;

namespace {

constexpr Qt::KeyboardModifiers win = Qt::MetaModifier, ctrl = Qt::ControlModifier, alt = Qt::AltModifier, shift = Qt::ShiftModifier;
constexpr const char* letters = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
constexpr const char* digitsAndSigns = "0123456789`-=[]\\;',./";
constexpr std::pair<int, const char*> navigation[]{{Qt::Key_Insert, "Ins"}, {Qt::Key_Delete, "Del"}, {Qt::Key_Home, "Home"},
                                                   {Qt::Key_End, "End"}, {Qt::Key_PageUp, "PgUp"}, {Qt::Key_PageDown, "PgDown"}};

// The combination in words, or the reason against it.
QString answerTo(const Stroke& stroke)
{
    const auto answer = hotkeyOf(stroke);
    if (const auto* keys = std::get_if<QKeySequence>(&answer)) {
        CHECK_FALSE(refusalOf(*keys));
        CHECK(QKeySequence(keys->toString(QKeySequence::PortableText), QKeySequence::PortableText) == *keys);
        return hotkeyText(*keys);
    }
    switch (std::get<Refusal>(answer)) {
    case Refusal::NoModifier: return "no modifier";
    case Refusal::UsedByPrograms: return "programs";
    case Refusal::LayoutSwitch: return "layout";
    case Refusal::Console: return "console";
    case Refusal::WrongKey: return "wrong key";
    case Refusal::ShiftNeedsLetter: return "shift";
    case Refusal::NeedsWin: return "needs Win";
    case Refusal::NumberPad: return "number pad";
    }
    return {};
}

} // namespace

TEST_CASE("Which combinations suit")
{
    struct Row { Qt::KeyboardModifiers held; QString prefix; const char *letter, *sign, *function, *navigation; }; // "": suits
    for (const Row& row : {
             Row{{}, "", "no modifier", "no modifier", "no modifier", "needs Win"},
             Row{shift, "", "no modifier", "no modifier", "no modifier", "needs Win"},
             Row{ctrl, "Ctrl+", "programs", "programs", "", "needs Win"},
             Row{alt, "Alt+", "programs", "programs", "", "needs Win"},
             Row{ctrl | alt, "Ctrl+Alt+", "", "", "console", "needs Win"},
             Row{ctrl | shift, "", "layout", "layout", "layout", "layout"},
             Row{alt | shift, "", "layout", "layout", "layout", "layout"},
             Row{ctrl | alt | shift, "", "layout", "layout", "layout", "layout"},
             Row{win, "Win+", "", "", "", ""},
             Row{win | shift, "Win+Shift+", "", "shift", "", ""},
             Row{win | ctrl, "Win+Ctrl+", "", "", "", ""},
             Row{win | alt, "Win+Alt+", "", "", "", ""},
             Row{win | ctrl | alt, "Win+Ctrl+Alt+", "", "", "console", "needs Win"},
             Row{win | ctrl | shift, "", "layout", "layout", "layout", "layout"},
             Row{win | alt | shift, "", "layout", "layout", "layout", "layout"},
             Row{win | ctrl | alt | shift, "", "layout", "layout", "layout", "layout"},
         }) {
        const auto check = [&](int key, const QString& name, const char* reason) {
            INFO("held " << row.held.toInt() << ", key " << name.toStdString());
            CHECK(answerTo({row.held, key, 0}) == (*reason ? QString(reason) : row.prefix + name));
        };
        for (const char* key = letters; *key; ++key)
            check(*key, QString(QLatin1Char(*key)), row.letter);
        for (const char* key = digitsAndSigns; *key; ++key)
            check(*key, QString(QLatin1Char(*key)), row.sign);
        for (int number = 1; number <= 12; ++number)
            check(Qt::Key_F1 + number - 1, QString("F%1").arg(number), row.function);
        for (const auto& [key, name] : navigation)
            check(key, name, row.navigation);
        for (const int key : {int(Qt::Key_Pause), int(Qt::Key_Space), int(Qt::Key_Tab), int(Qt::Key_Left), int(Qt::Key_F13),
                              int(Qt::Key_VolumeUp), int(Qt::Key_unknown), int(Qt::Key_Exclam)})
            check(key, {}, "wrong key");
    }
    CHECK(answerTo({win | Qt::KeypadModifier, Qt::Key_5, 84}) == "number pad"); // on the number pad
    CHECK(answerTo({win | Qt::KeypadModifier, Qt::Key_Minus, 82}) == "number pad");
    for (const auto& [key, name] : navigation)
        CHECK(answerTo({win | Qt::KeypadModifier, key, 90}) == "number pad");
    CHECK(answerTo({win | Qt::GroupSwitchModifier, Qt::Key_V, 55}) == "wrong key"); // AltGr

    // Kept ones have no place of a key.
    CHECK(refusalOf(QKeySequence("Meta+Num+5")) == Refusal::NumberPad);
    CHECK(refusalOf(QKeySequence("Meta+B, Meta+C")) == Refusal::WrongKey);
    CHECK(refusalOf(QKeySequence("Ctrl+C")) == Refusal::UsedByPrograms);
    CHECK(refusalOf(QKeySequence()) == Refusal::WrongKey);
}

TEST_CASE("Key meant in other layouts")
{
    struct Case { Stroke stroke; const char* expected; };
    for (const Case& c : {
             Case{{win, 0x41c, 55}, "Win+V"},          // М
             Case{{win, 0x411, 59}, "Win+,"},          // Б
             Case{{win, 0x401, 49}, "Win+`"},          // Ё
             Case{{win, 0x42e, 60}, "Win+."},          // Ю
             Case{{win, 0x416, 47}, "Win+;"},          // Ж
             Case{{win, 0x42d, 48}, "Win+'"},          // Э
             Case{{win, 0x425, 34}, "Win+["},          // Х
             Case{{win, 0x42a, 35}, "Win+]"},          // Ъ
             Case{{win, Qt::Key_Period, 61}, "Win+/"}, // the point of the Russian layout
             Case{{win, Qt::Key_Period, 60}, "Win+."}, // that of the English one
             Case{{win, Qt::Key_Slash, 61}, "Win+/"},
             Case{{win, Qt::Key_Backslash, 51}, "Win+\\"},
             Case{{alt, 0x41c, 55}, "programs"},
             Case{{win | shift, 0x41c, 55}, "Win+Shift+V"},
             Case{{win | shift, Qt::Key_Comma, 61}, "shift"},
             Case{{win | shift, Qt::Key_Exclam, 10}, "shift"},
             Case{{win, 0x41c, 0}, "wrong key"},
             // Another Latin layout: the sign counts, not the place.
             Case{{win, Qt::Key_V, 60}, "Win+V"},
             Case{{win, Qt::Key_Z, 29}, "Win+Z"},
             Case{{win, Qt::Key_Ampersand, 10}, "Win+1"},
         }) {
        INFO("key " << c.stroke.key << " at " << c.stroke.scanCode);
        CHECK(answerTo(c.stroke) == c.expected);
    }
    CHECK(hotkeyText(meantBy({alt, 0x41c, 55})) == "Alt+V"); // for the sentence about it
}

TEST_CASE("Place of a key on the English keyboard")
{
    for (const auto& [key, place] : {std::pair(int(Qt::Key_1), 10U), {Qt::Key_V, 55U}, {Qt::Key_QuoteLeft, 49U}, {Qt::Key_Slash, 61U},
                                     {Qt::Key_F1, 67U}, {Qt::Key_F10, 76U}, {Qt::Key_F11, 95U}, {Qt::Key_F12, 96U}, {Qt::Key_Insert, 118U}, {Qt::Key_Delete, 119U},
                                     {Qt::Key_Home, 110U}, {Qt::Key_End, 115U}, {Qt::Key_PageUp, 112U}, {Qt::Key_PageDown, 117U}})
        CHECK(usualPlaceOf(key) == place);
}

TEST_CASE("Names of combinations")
{
    CHECK(hotkeyText(QKeySequence("Ctrl+Meta+Shift+Alt+V")) == "Win+Ctrl+Alt+Shift+V");
    CHECK(hotkeyText({}) == "");
    // Plasma's settings allow more than the rules.
    CHECK(hotkeyText(QKeySequence("Ctrl+Shift+Ins")) == "Ctrl+Shift+Ins");
    CHECK(hotkeyText(QKeySequence("Meta+Num+5")) == "Win+Num+5");

    CHECK(acceleratorOf(QKeySequence("Meta+Ctrl+Alt+Shift+V")) == "<Super><Control><Alt><Shift>v");
    CHECK(acceleratorOf(QKeySequence("Ctrl+Alt+F12")) == "<Control><Alt>F12");
    CHECK(acceleratorOf({}) == "");
    CHECK(acceleratorOf(QKeySequence("Meta+Num+5")) == "");
    for (const auto& [keys, name] : {std::pair("Meta+Ins", "<Super>Insert"), {"Meta+Shift+Del", "<Super><Shift>Delete"}, {"Meta+Ctrl+Home", "<Super><Control>Home"},
                                     {"Meta+Alt+End", "<Super><Alt>End"}, {"Meta+PgUp", "<Super>Page_Up"}, {"Meta+PgDown", "<Super>Page_Down"}})
        CHECK(acceleratorOf(QKeySequence(keys)) == name);
    const QStringList names{"0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "grave", "minus", "equal", "bracketleft", "bracketright", "backslash",
                            "semicolon", "apostrophe", "comma", "period", "slash"};
    for (qsizetype i = 0; i < names.size(); ++i)
        CHECK(acceleratorOf(QKeySequence(Qt::META | Qt::Key(digitsAndSigns[i]))) == "<Super>" + names[i]);

    const Wording russian(Language::Russian), english(Language::English);
    CHECK(refusalText(Refusal::UsedByPrograms, "Ctrl+C", russian) == "Ctrl+C используют сами программы. Добавьте Win.");
    CHECK(refusalText(Refusal::LayoutSwitch, "Win+Ctrl+Alt+Shift+V", russian)
          == "Сочетание с Ctrl+Shift может переключить раскладку. Выберите другое.");
    CHECK(refusalText(Refusal::LayoutSwitch, "Alt+Shift+V", english) == "A combination with Alt+Shift can switch the keyboard layout. Choose another one.");
    CHECK(refusalText(Refusal::Console, "Ctrl+Alt+F2", english) == "Ctrl+Alt+F2 opens a text console. Choose another one.");
    CHECK(refusalText(Refusal::NeedsWin, "Win+Ctrl+Alt+Del", russian) == "Del подойдёт с Win, Win+Shift, Win+Ctrl или Win+Alt.");
    CHECK(refusalText(Refusal::NeedsWin, "Ins", english) == "Ins will do with Win, Win+Shift, Win+Ctrl or Win+Alt.");
    CHECK(refusalText(Refusal::NumberPad, "Win+Num+Ins", russian) == "Клавиши цифрового блока не подойдут.");
    CHECK(refusalText(Refusal::WrongKey, "Win+Pause", russian) == "Подойдёт буква, цифра, знак или F1–F12, а с Win ещё Ins, Del, Home, End, PgUp и PgDown.");
    CHECK(refusalText(Refusal::ShiftNeedsLetter, "Win+Shift+5", russian) == "С Win+Shift подойдёт буква, F1–F12, Ins, Del, Home, End, PgUp или PgDown.");
}
