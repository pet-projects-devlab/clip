#include "desktop_fixture.hpp"
#include "held_keys.hpp"
#include "hotkey_field.hpp"
#include "latin_keys.hpp"

#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QVBoxLayout>
#include <QWindow>

using namespace clip::app;
using namespace clip::test;

namespace {

// One of Clip's windows as a program of its own, with keys that come from the desktop.
class KeyedWindow {
public:
    KeyedWindow(Desktop& desktop, const QString& which) : m_desktop(desktop), m_program(thisProgram(), {"--window", which})
    {
        m_program.waitForOutput();
        if (desktop.isWayland)
            desktop.kwin->activate("org.example.window", 200);
        REQUIRE(becomes([](const QJsonObject& now) { return now["active"].toBool(); }, 10'000));
    }
    QString now(const char* what) { return (read(), m_now[QLatin1String(what)].toVariant().toString()); }
    void tell(const QByteArray& line)
    {
        m_program.write(line + '\n');
        QTest::qWait(100);
    }
    void press(const QString& keys) { m_desktop.press({keys}); }
    // Presses the keys. True: then this is so, and it was not before.
    [[nodiscard]] bool gives(const QString& keys, const char* what, const QString& expected)
    {
        if (now(what) == expected)
            return false;
        press(keys);
        return becomes([&](const QJsonObject& now) { return now[QLatin1String(what)].toVariant().toString() == expected; }, 2'000);
    }

private:
    template <class Condition>
    bool becomes(Condition condition, int ms)
    {
        return eventually([&] { return read(), condition(m_now); }, ms);
    }
    void read()
    {
        m_said += m_program.output();
        for (qsizetype end; (end = m_said.indexOf('\n')) >= 0; m_said.remove(0, end + 1))
            m_now = QJsonDocument::fromJson(m_said.first(end)).object();
    }
    Desktop& m_desktop;
    OtherProgram m_program;
    QByteArray m_said;
    QJsonObject m_now;
};

// KWin or X11 with these layouts, the first one active, as long as it lives.
struct Layouts {
    Layouts(bool isWayland, const char* names) : desktop(isWayland, {.layouts = names})
    {
        if (!isWayland)
            REQUIRE(QProcess::execute("setxkbmap", {"-layout", names}) == 0);
    }
    ~Layouts()
    {
        if (!desktop.isWayland)
            QProcess::execute("setxkbmap", {"-layout", "us"});
    }
    Desktop desktop;
};

// Keys as the desktop gives them to a window, and what its widget gets.
class PlayedKeys : public QWidget {
public:
    PlayedKeys() : field(new HotkeyField("hotkey", wording, {}))
    {
        auto* layout = new QVBoxLayout(this);
        layout->addWidget(field);
        layout->addWidget(text);
        setFocusPolicy(Qt::StrongFocus);
        show();
        REQUIRE(QTest::qWaitForWindowActive(this));
        setFocus();
    }
    // What the widget with the keyboard gets: the key, and whether it is a repeat.
    QString gets(QEvent::Type type, Qt::KeyboardModifiers held, int key, quint32 place, bool isRepeat = false)
    {
        said.clear();
        QApplication::focusWidget()->installEventFilter(this);
        QKeyEvent event(type, key, held, place, 77, 88, "x", isRepeat);
        QApplication::sendEvent(windowHandle(), &event);
        return said.join(", ");
    }
    QString down(Qt::KeyboardModifiers held, int key, quint32 place, bool isRepeat = false) { return gets(QEvent::KeyPress, held, key, place, isRepeat); }
    QString up(Qt::KeyboardModifiers held, int key, quint32 place, bool isRepeat = false) { return gets(QEvent::KeyRelease, held, key, place, isRepeat); }

    const Wording wording{Language::Russian};
    HotkeyField* field;
    QLineEdit* text = new QLineEdit;
    QStringList said;

protected:
    bool eventFilter(QObject*, QEvent* event) override
    {
        if (event->type() != QEvent::KeyPress && event->type() != QEvent::KeyRelease)
            return false;
        const auto& key = *static_cast<QKeyEvent*>(event);
        said << named(key.key(), key.nativeScanCode(), key.isAutoRepeat());
        CHECK(key.nativeVirtualKey() == 77);
        CHECK(key.nativeModifiers() == 88);
        CHECK(key.text() == "x");
        return true;
    }

public:
    static QString named(int key, quint32 place, bool isRepeat = false) { return QStringLiteral("%1 at %2%3").arg(key, 0, 16).arg(place).arg(isRepeat ? " again" : ""); }
};

constexpr int russianC = 0x421, russianA = 0x424;
constexpr quint32 placeOfC = 54, placeOfA = 38;

} // namespace

TEST_CASE("Keys that stay as they are")
{
    PlayedKeys window;
    const LatinKeys filter;
    const auto stays = [&](Qt::KeyboardModifiers held, int key, quint32 place) {
        INFO(QString::number(key, 16).toStdString() << " held with " << held.toInt());
        CHECK(window.down(held, key, place) == PlayedKeys::named(key, place));
        CHECK(window.up(held, key, place) == PlayedKeys::named(key, place));
    };
    const auto ctrl = Qt::ControlModifier;
    for (const auto& [key, place] : {std::pair(int(Qt::Key_Odiaeresis), 47U), {Qt::Key_Udiaeresis, 34}, {Qt::Key_Z, 29}, {Qt::Key_A, 24}, {Qt::Key_Eacute, 11},
                                     {Qt::Key_Odiaeresis, 59}, {0x11e, 34}, {0x15e, 47}, {Qt::Key_Semicolon, 59}, {Qt::Key_Period, 61}, {Qt::Key_Comma, 61},
                                     {Qt::Key_1, 10}, {Qt::Key_Escape, 9}, {Qt::Key_Control, 37}, {Qt::Key_unknown, 54}})
        stays(ctrl, key, place);
    for (const Qt::KeyboardModifiers held : {Qt::KeyboardModifiers(), {Qt::ShiftModifier}, ctrl | Qt::AltModifier, ctrl | Qt::MetaModifier, {Qt::AltModifier}, {Qt::MetaModifier}})
        stays(held, russianC, placeOfC);
    window.field->setFocus();
    stays(ctrl, russianC, placeOfC);
}

TEST_CASE("Keys during a composition")
{
    PlayedKeys window;
    const LatinKeys filter;
    const auto ctrl = Qt::ControlModifier;
    const QString same = PlayedKeys::named(russianC, placeOfC), changed = PlayedKeys::named(Qt::Key_C, placeOfC);
    const auto compose = [&](const QString& composed, const QString& done = {}) { // as an input method does it
        QInputMethodEvent event(composed, {});
        event.setCommitString(done);
        QApplication::sendEvent(window.text, &event);
    };
    window.text->setFocus();
    CHECK(window.down(ctrl, russianC, placeOfC) == changed);
    compose("при");
    CHECK(window.up(ctrl, russianC, placeOfC) == changed); // pressed before
    for (int i = 0; i < 2; ++i) {
        CHECK(window.down(ctrl, russianC, placeOfC) == same);
        CHECK(window.up(ctrl, russianC, placeOfC) == same);
        compose("прив");
    }
    compose({}, "привет");
    CHECK(window.text->text() == "привет");
    CHECK(window.down(ctrl, russianC, placeOfC) == changed);
    CHECK(window.up(ctrl, russianC, placeOfC) == changed);
    compose("да");
    compose({}); // given up
    CHECK(window.down(ctrl, russianC, placeOfC) == changed);
    CHECK(window.up(ctrl, russianC, placeOfC) == changed);
    compose("да");
    window.setFocus(); // left in the middle
    CHECK(window.down(ctrl, russianC, placeOfC) == changed);
    CHECK(window.up(ctrl, russianC, placeOfC) == changed);
    window.text->setFocus();
    CHECK(window.down(ctrl, russianC, placeOfC) == changed);
    CHECK(window.up(ctrl, russianC, placeOfC) == changed);
}

TEST_CASE("Release belongs to its press")
{
    PlayedKeys window;
    HeldKeys held;
    const LatinKeys filter;
    const auto ctrl = Qt::ControlModifier;
    const QString c = PlayedKeys::named(Qt::Key_C, placeOfC), again = PlayedKeys::named(Qt::Key_C, placeOfC, true);

    CHECK(window.down(ctrl, russianC, placeOfC) == c);
    CHECK_FALSE(held.isEmpty());
    CHECK(window.up(ctrl, russianC, placeOfC, true) == again); // so X11 repeats
    CHECK(window.down(ctrl, russianC, placeOfC, true) == again);
    CHECK(window.up(ctrl, russianC, placeOfC) == c);
    CHECK(held.isEmpty());

    CHECK(window.down(ctrl | Qt::ShiftModifier, russianC, placeOfC) == c);
    CHECK(window.down(ctrl, russianA, placeOfA) == PlayedKeys::named(Qt::Key_A, placeOfA));
    CHECK(window.up({}, russianC, placeOfC) == c); // Ctrl went first
    CHECK(window.up({}, Qt::Key_Q, placeOfA) == PlayedKeys::named(Qt::Key_A, placeOfA)); // now a French layout
    CHECK(held.isEmpty());

    CHECK(window.down(ctrl, russianC, placeOfC) == c);
    CHECK(window.down({}, russianC, placeOfC, true) == PlayedKeys::named(russianC, placeOfC, true)); // Ctrl is up: from now on it types
    CHECK(window.up({}, russianC, placeOfC) == PlayedKeys::named(russianC, placeOfC));
    CHECK(held.isEmpty());
    CHECK(window.down({}, russianC, placeOfC) == PlayedKeys::named(russianC, placeOfC));
    CHECK(window.up(ctrl, russianC, placeOfC) == PlayedKeys::named(russianC, placeOfC)); // Ctrl came later
    CHECK(held.isEmpty());
}

TEST_CASE("Window keys with other layouts")
{
    const bool isWayland = GENERATE(true, false);
    const char* layouts = GENERATE("ru", "ua", "ru,us", "us");
    INFO((isWayland ? "KWin, " : "X11, ") << layouts);
    Layouts with(isWayland, layouts);
    {
        KeyedWindow main(with.desktop, "main");
        CHECK(main.gives("ctrl+c", "clipboard", "beta"));
        CHECK(main.gives("ctrl+p", "entries", "*beta alpha"));
        CHECK(main.gives("ctrl+comma", "settings", "1"));
        if (QByteArray(layouts) != "us") // there Shift gives the comma that one sees on the key beside the right Shift
            CHECK(main.gives("ctrl+shift+slash", "settings", QString::number(main.now("settings").toInt() + 1)));
        if (QByteArray(layouts).size() == 2 && QByteArray(layouts) != "us") // the letter there is the comma of the English keyboard, with Shift too
            CHECK(main.gives("ctrl+shift+comma", "settings", QString::number(main.now("settings").toInt() + 1)));
        main.tell("focus list");
        CHECK(main.gives("ctrl+f", "focus", "search"));
        const QString entries = main.now("entries");
        CHECK(main.gives("delete", "entries", "alpha"));
        CHECK(main.gives("ctrl+z", "entries", entries));
    }
    {
        KeyedWindow help(with.desktop, "help");
        help.tell("focus text");
        CHECK(help.gives("ctrl+f", "focus", "helpSearch"));
    }
}

TEST_CASE("Text keys with other layouts")
{
    const bool isWayland = GENERATE(true, false);
    const char* layouts = GENERATE("ru", "ua", "ru,us", "us");
    INFO((isWayland ? "KWin, " : "X11, ") << layouts);
    Layouts with(isWayland, layouts);
    for (const auto& [which, field, page] : {std::tuple("main", "search", "previewText"), {"help", "helpSearch", "text"}, {"programs", "programSearch", ""}}) {
        INFO(which);
        KeyedWindow window(with.desktop, which);
        window.tell(QByteArray("focus ") + field);
        window.tell("set abc");
        CHECK(window.gives("ctrl+a", "marked", "abc"));
        window.tell("mark");
        CHECK(window.gives("ctrl+c", "clipboard", "abc"));
        CHECK(window.gives("ctrl+x", "text", ""));
        window.tell("set");
        CHECK(window.gives("ctrl+v", "text", "abc"));
        window.tell("set abc");
        CHECK(window.gives("1", "text", "abc1"));
        CHECK(window.gives("ctrl+z", "text", "abc"));
        CHECK(window.gives("ctrl+shift+z", "text", "abc1"));
        window.tell("set");
        if (*page) {
            QTest::qWait(500); // the list and the preview come back
            window.tell(QByteArray("focus ") + page);
            const QString text = window.now("text");
            REQUIRE_FALSE(text.isEmpty());
            CHECK(window.gives("ctrl+a", "marked", text));
            CHECK(window.gives("ctrl+c", "clipboard", text));
        }
    }
}
