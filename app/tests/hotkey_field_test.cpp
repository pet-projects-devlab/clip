#include "desktop_fixture.hpp"
#include "hotkey_field.hpp"
#include "theme.hpp"

#include <QDialog>
#include <QLineEdit>
#include <QPainter>
#include <QTimer>
#include <QVBoxLayout>

using namespace clip::app;
using namespace clip::test;

namespace {

constexpr const char* waiting = "Нажмите сочетание…";

// The program with the field, as it stands in Clip, beside another one that has Ctrl+Alt+V. Clip has Ctrl+Alt+H.
class Entering {
public:
    explicit Entering(bool isWayland, const QByteArray& layouts = "us")
        : desktop(isWayland, {.hasShortcuts = true, .layouts = layouts}),
          other(thisProgram(), isWayland ? QStringList{"--plasma-hotkey", "other", "Ctrl+Alt+V"} : QStringList{"--x11-hotkey"})
    {
        other.waitForOutput();
        REQUIRE(other.output().startsWith("has"));
        start();
    }
    void start(const QString& free = "Win+B")
    {
        m_said.clear();
        qputenv("XDG_CURRENT_DESKTOP", desktop.isWayland ? "KDE" : "");
        clip.emplace(thisProgram(), QStringList{"--hotkey-field", QString(free).replace("Win", "Meta")});
        qunsetenv("XDG_CURRENT_DESKTOP");
        activate();
        REQUIRE(eventually([&] { // the desktop gives the combinations after the start
            desktop.press({"ctrl+alt+h"});
            return says("pressed history", 300);
        }, 5'000));
        m_said.clear();
    }
    void activate()
    {
        if (desktop.isWayland) {
            QTest::qWait(300);
            desktop.kwin->activate("org.example.hotkey", 200);
        }
        REQUIRE(says("active", 10'000));
    }
    // This line comes. What came before it is forgotten.
    [[nodiscard]] bool says(const QString& line, int ms = 3'000)
    {
        return eventually([&] {
            read();
            const auto place = m_said.indexOf(line);
            if (place >= 0)
                m_said.remove(0, place + 1);
            return place >= 0;
        }, ms);
    }
    // Everything that it has said since, without what the field shows.
    QStringList said()
    {
        QTest::qWait(200);
        read();
        QStringList result = std::exchange(m_said, {});
        result.removeIf([](const QString& line) { return line.startsWith("shows "); });
        return result;
    }
    void press(const QStringList& keys) { desktop.press(keys); }
    [[nodiscard]] bool isOtherPressed()
    {
        QTest::qWait(200);
        return other.output().contains("pressed");
    }
    // The desktop's shortcuts and those of Clip act.
    void checkShortcutsAct()
    {
        (void)said();
        press({"ctrl+alt+v"});
        CHECK(isOtherPressed());
        press({"ctrl+alt+h"});
        CHECK(says("pressed history"));
    }

    Desktop desktop;
    OtherProgram other;
    std::optional<OtherProgram> clip;

private:
    void read()
    {
        m_bytes += clip->output();
        for (qsizetype end; (end = m_bytes.indexOf('\n')) >= 0; m_bytes.remove(0, end + 1))
            m_said << QString::fromUtf8(m_bytes.first(end));
    }
    QByteArray m_bytes;
    QStringList m_said;
};

// The field in a window that Esc closes, with keys played by the test.
class PlayedField {
public:
    PlayedField()
    {
        auto* layout = new QVBoxLayout(&window);
        layout->addWidget(field);
        layout->addWidget(text);
        field->setPurpose("Быстрая вставка");
        field->setKeys(QKeySequence("Ctrl+Alt+V"));
        QObject::connect(field, &HotkeyField::refused, field, [this](Refusal refusal, const QString& keys) {
            said << "refused " + keys;
            reason = refusal;
        });
        QObject::connect(field, &HotkeyField::chosen, field, [this](const QKeySequence& keys) { said << "chosen " + hotkeyText(keys); });
        QObject::connect(field, &HotkeyField::ended, field, [this] { said << "ended"; });
        window.show();
        REQUIRE(QTest::qWaitForWindowActive(&window));
        field->setFocus();
    }
    // Not by QTest, which presses and releases the modifiers as well.
    void down(int key, Qt::KeyboardModifiers held = {}, quint32 place = 0) { send(QEvent::KeyPress, key, held, place); }
    void up(int key, Qt::KeyboardModifiers held = {}, quint32 place = 0) { send(QEvent::KeyRelease, key, held, place); }
    void send(QEvent::Type type, int key, Qt::KeyboardModifiers held, quint32 place)
    {
        REQUIRE(QApplication::focusWidget());
        QKeyEvent event(type, key, held, place, 0, 0);
        QApplication::sendEvent(QApplication::focusWidget(), &event);
    }
    void repeat(int key, Qt::KeyboardModifiers held = {})
    {
        for (const auto type : {QEvent::KeyRelease, QEvent::KeyPress}) {
            QKeyEvent event(type, key, held, {}, true);
            QApplication::sendEvent(QApplication::focusWidget(), &event);
        }
    }
    void tap(int key, Qt::KeyboardModifiers held = {}) { down(key, held), up(key, held); }
    QStringList take() { return std::exchange(said, {}); }

    QDialog window;
    HotkeyField* field = new HotkeyField("hotkey", Wording(Language::Russian), {}); // where nothing can be held back
    QLineEdit* text = new QLineEdit;
    QStringList said;
    std::optional<Refusal> reason;
};

} // namespace

TEST_CASE("Shortcuts rest while entering")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Entering test(isWayland);
    test.checkShortcutsAct();

    test.press({"space"});
    REQUIRE(test.says(QString("shows ") + waiting));
    test.press({"ctrl+alt+v", "ctrl+alt+h"});
    CHECK(test.said() == QStringList{"chosen Ctrl+Alt+V", "chosen Ctrl+Alt+H"});
    CHECK_FALSE(test.isOtherPressed());

    test.press({"esc"});
    CHECK(test.said() == QStringList{"ended Ctrl+Alt+V"});
    test.checkShortcutsAct();

    // They rest until all keys are up, not only until a combination is accepted.
    test.press({"space", "down:meta", "down:b", "wait:1200", "up:b", "ctrl+alt+v"});
    CHECK(test.said() == QStringList{"chosen Win+B", "ended Win+B"});
    CHECK_FALSE(test.isOtherPressed());
    test.press({"up:meta"});
    test.checkShortcutsAct();

    // The field goes while it holds them back.
    test.press({"space", "backspace"});
    CHECK(test.says("shows nothing"));
    test.checkShortcutsAct();
}

TEST_CASE("Entering is given up")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Entering test(isWayland);
    for (const char* key : {"esc", "tab"}) {
        INFO(key);
        test.press({"enter"});
        REQUIRE(test.says(QString("shows ") + waiting));
        test.press({key});
        CHECK(test.said() == QStringList{"ended Ctrl+Alt+V"});
        test.checkShortcutsAct();
    }
    test.press({"space", "down:ctrl", "wait:100"});
    REQUIRE(test.says("shows Ctrl+…"));
    {
        Field above(test.desktop, "org.example.above");
        CHECK(test.says("ended Ctrl+Alt+V"));
        test.press({"up:ctrl"});
        test.checkShortcutsAct();
        test.press({"a"});
        CHECK(above.gets("a"));
    }
    test.activate();
    (void)test.said();
    // Another field of the same window takes letters as before.
    test.press({"tab", "x", "y"});
    CHECK(test.said() == QStringList{"text x", "text xy"});
}

TEST_CASE("Clip ends while entering")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Entering test(isWayland);
    test.press({"space", "ctrl+alt+v"});
    REQUIRE(test.says("chosen Ctrl+Alt+V"));
    REQUIRE_FALSE(test.isOtherPressed());
    test.clip->kill();
    test.press({"ctrl+alt+v"});
    CHECK(test.isOtherPressed());
    test.start();
    test.checkShortcutsAct();
}

TEST_CASE("Combination entered with the Russian layout")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Entering test(isWayland, "ru,us");
    const auto setKeymap = [](const QString& layouts) {
        REQUIRE(QProcess::execute("setxkbmap", {"-layout", layouts}) == 0);
        QTest::qWait(300);
    };
    if (isWayland) {
        test.press({"space", "down:meta", "v", "comma", "grave", "slash", "up:meta"}); // KWin lets all keys go when clip-keys ends
    } else {
        test.press({"space", "down:meta"});
        setKeymap("ru,us"); // while entering, with a key held
        test.press({"v", "comma", "grave", "slash", "up:meta"});
    }
    CHECK(test.said() == QStringList{"chosen Win+V", "chosen Win+,", "chosen Win+`", "chosen Win+/"});
    test.press({"alt+v", "ctrl+v", "ctrl+shift+v", "altgr+v", "meta+f5", "meta+5"});
    CHECK(test.said() == QStringList{"refused Alt+V", "refused Ctrl+V", "refused Ctrl+Shift+V", "refused Alt+V", "chosen Win+F5", "chosen Win+5"});
    test.press({"esc", "tab", "v"});
    CHECK(test.said() == QStringList{"ended Ctrl+Alt+V", "text м"});
    if (!isWayland)
        setKeymap("us");
}

TEST_CASE("Navigation keys of the number pad")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Entering test(isWayland);
    test.press({"space", "meta+kp0", "meta+kpdot", "meta+kp7", "meta+kp1", "meta+kp9", "meta+kp3"});
    CHECK(test.said() == QStringList{"refused Win+Num+Ins", "refused Win+Num+Del", "refused Win+Num+Home", "refused Win+Num+End", "refused Win+Num+PgUp",
                                     "refused Win+Num+PgDown"});
    test.press({"numlock", "meta+kp0", "meta+shift+kp0", "numlock", "meta+insert"});
    CHECK(test.said() == QStringList{"refused NumLock", "refused Win+Num+0", "refused Win+Shift+Num+Ins", "refused NumLock", "chosen Win+Ins"});
}

TEST_CASE("Space that began entering is still held")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Entering test(isWayland);
    test.press(isWayland ? QStringList{"down:space", "wait:1500", "up:space"}
                         : QStringList{"down:space", "wait:800", "repeat:space", "wait:700", "up:space"});
    CHECK(test.said().isEmpty());
    test.press({"space"});
    CHECK(test.said() == QStringList{"refused Space"});
}

TEST_CASE("Keys shown while entering")
{
    PlayedField test;
    CHECK(test.field->text() == "Ctrl+Alt+V");
    CHECK(test.field->accessibleName() == "Быстрая вставка: Ctrl+Alt+V");
    test.tap(Qt::Key_Return);
    CHECK(test.field->text() == waiting);
    CHECK(test.field->accessibleName() == QString("Быстрая вставка: ") + waiting);

    // Both Ctrl keys, by their places.
    test.down(Qt::Key_Control, {}, 37);
    test.down(Qt::Key_Control, {}, 105);
    test.down(Qt::Key_Meta);
    CHECK(test.field->text() == "Win+Ctrl+…");
    test.up(Qt::Key_Control, {}, 37);
    CHECK(test.field->text() == "Win+Ctrl+…");
    test.up(Qt::Key_Control, {}, 105);
    CHECK(test.field->text() == "Win+…");
    test.up(Qt::Key_Meta);
    CHECK(test.field->text() == waiting);
    // Alt with Shift is called Meta by the keymap.
    test.down(Qt::Key_Shift);
    test.down(Qt::Key_Meta, Qt::ShiftModifier, 64);
    CHECK(test.field->text() == "Alt+Shift+…");
    test.up(Qt::Key_Meta, Qt::ShiftModifier, 64);
    test.up(Qt::Key_Shift);
    CHECK(test.take().isEmpty());

    // Where the right Alt is AltGr.
    test.down(Qt::Key_AltGr);
    CHECK(test.field->text() == waiting);
    test.tap(Qt::Key_V);
    CHECK(test.take() == QStringList{"refused V"});
    CHECK(test.reason == Refusal::WrongKey);
    test.up(Qt::Key_AltGr);

    // Refused: the reason can be read aloud, and it goes on.
    test.down(Qt::Key_Control);
    test.tap(Qt::Key_C, Qt::ControlModifier);
    CHECK(test.take() == QStringList{"refused Ctrl+C"});
    CHECK(test.reason == Refusal::UsedByPrograms);
    CHECK(test.field->accessibleDescription() == "Ctrl+C используют сами программы. Добавьте Win.");
    CHECK(test.field->text() == "Ctrl+…");
    test.up(Qt::Key_Control);

    // While an answer is awaited further keys do nothing; the second of two keys pressed at once neither.
    test.down(Qt::Key_Meta);
    test.down(Qt::Key_B, Qt::MetaModifier);
    test.down(Qt::Key_N, Qt::MetaModifier);
    CHECK(test.take() == QStringList{"chosen Win+B"});
    CHECK(test.field->text() == "Win+B");
    CHECK(test.field->accessibleDescription() == "");
    test.field->answer(false);
    CHECK(test.field->text() == "Win+…");
    test.repeat(Qt::Key_N, Qt::MetaModifier);
    test.up(Qt::Key_N, Qt::MetaModifier);
    test.up(Qt::Key_B, Qt::MetaModifier);
    CHECK(test.take().isEmpty());
    test.down(Qt::Key_B, Qt::MetaModifier);
    test.up(Qt::Key_Meta); // before the key
    CHECK(test.take() == QStringList{"chosen Win+B"});
    test.field->setKeys(QKeySequence("Meta+B"));
    test.field->answer(true);
    CHECK(test.take() == QStringList{"ended"});
    CHECK(test.field->text() == "Win+B");
    test.up(Qt::Key_B);

    // Nothing in place of a combination.
    test.tap(Qt::Key_Space);
    test.tap(Qt::Key_Backspace);
    CHECK(test.take() == QStringList{"chosen "});
    test.field->setKeys({});
    test.field->answer(true);
    CHECK(test.field->text() == "Не задано");
    test.field->answer(false); // one that comes too late
    CHECK(test.field->text() == "Не задано");
}

TEST_CASE("Ways to give up entering inside the window")
{
    PlayedField test;
    test.tap(Qt::Key_Space);
    test.down(Qt::Key_Escape);
    CHECK(test.take() == QStringList{"ended"});
    test.repeat(Qt::Key_Escape); // held a little too long
    test.up(Qt::Key_Escape);
    CHECK(test.window.isVisible());
    test.repeat(Qt::Key_Return); // held since it did something else
    CHECK(test.field->text() == "Ctrl+Alt+V");

    QTest::mouseClick(test.field, Qt::LeftButton);
    CHECK(test.field->text() == waiting);
    CHECK(test.field->hasFocus());
    QTest::mouseClick(test.field, Qt::LeftButton);
    CHECK(test.field->text() == waiting);
    CHECK(test.take().isEmpty());
    QTest::mouseClick(&test.window, Qt::LeftButton, {}, {2, 2}); // where nothing takes the keyboard
    CHECK(test.take() == QStringList{"ended"});
    CHECK(test.field->text() == "Ctrl+Alt+V");

    // An answer that is awaited when it ends.
    test.tap(Qt::Key_Space);
    test.tap(Qt::Key_B, Qt::MetaModifier);
    test.text->setFocus();
    CHECK(test.take() == QStringList{"chosen Win+B", "ended"});
    test.field->answer(false);
    CHECK(test.field->text() == "Ctrl+Alt+V");

    test.field->setFocus();
    test.down(Qt::Key_Escape); // now it is the window's again
    CHECK_FALSE(test.window.isVisible());
}

TEST_CASE("Entering ends by itself")
{
    // On X11 the screen cannot be locked while Clip holds the keyboard.
    PlayedField test;
    auto* patience = test.field->findChild<QTimer*>();
    REQUIRE(patience);
    CHECK(patience->interval() == 30'000);
    patience->setInterval(400);
    test.tap(Qt::Key_Space);
    for (int i = 0; i < 4; ++i) { // each key begins it anew
        QTest::qWait(200);
        test.tap(Qt::Key_B);
    }
    CHECK(test.field->text() == waiting);
    test.take();
    CHECK(eventually([&] { return test.take() == QStringList{"ended"}; }));
    CHECK(test.field->text() == "Ctrl+Alt+V");
    CHECK(test.window.isVisible());
}

TEST_CASE("Window closes while entering")
{
    OtherProgram other(thisProgram(), {"--x11-hotkey"});
    other.waitForOutput();
    REQUIRE(other.output() == "has\n");
    const Desktop desktop(false);
    const auto isPressed = [&] {
        desktop.press({"ctrl+alt+v"});
        QTest::qWait(200);
        return other.output().contains("pressed");
    };
    QWidget window;
    QVBoxLayout layout(&window);
    auto* field = new HotkeyField("hotkey", Wording(Language::English), [](QWidget* widget) {
        return std::make_unique<ShortcutHold>(widget, Hotkeys::Kind::X11);
    });
    layout.addWidget(field);
    window.show();
    REQUIRE(QTest::qWaitForWindowActive(&window));
    field->click();
    CHECK(field->text() == "Press the keys…");
    CHECK_FALSE(isPressed());
    window.close();
    CHECK(isPressed());
    CHECK(field->text() == "Not set");
}

TEST_CASE("Field for a combination in both themes")
{
    for (const bool isDark : {false, true}) {
        for (const int points : {10, 20}) {
            QFont font = QApplication::font();
            font.setPointSize(points);
            const Look look(isDark, font);
            QWidget window;
            window.setPalette(paletteOf(look.colours()));
            QVBoxLayout layout(&window);
            const auto add = [&](const QString& keys) {
                auto* field = new HotkeyField("hotkey", Wording(Language::Russian), {});
                field->setKeys(QKeySequence(keys));
                layout.addWidget(field);
                field->setLook(look);
                CHECK(field->sizeHint().width() >= look.px(210));
                return field;
            };
            add("Ctrl+Alt+V");
            add({});
            const auto* longest = add("Meta+Ctrl+Alt+Shift+Backspace");
            CHECK(longest->sizeHint().width() > look.px(210));
            HotkeyField* entering[]{add("Meta+V"), add("Meta+V")};
            window.show();
            REQUIRE(QTest::qWaitForWindowActive(&window));
            // Only one enters at a time, so the pictures are put together.
            QImage image = window.grab().toImage();
            for (HotkeyField* field : entering) {
                field->click();
                if (field == entering[1])
                    QTest::keyPress(field, Qt::Key_Meta), QTest::keyPress(field, Qt::Key_Control);
                const QImage active = field->grab().toImage();
                CHECK(active.pixelColor(active.width() / 2, 4) == look.colours().accbg);
                QPainter(&image).drawImage(field->pos(), active);
            }
            image.save(QString("hotkey-field-%1-%2.png").arg(isDark ? "dark" : "light").arg(points));
        }
    }
}
