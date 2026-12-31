#include "desktop_fixture.hpp"
#include "hotkey_field.hpp"
#include "hotkeys_page.hpp"
#include "played_hotkeys.hpp"
#include "settings_fixture.hpp"

#include <QAccessible>
#include <QFileInfo>
#include <QScrollArea>
#include <QScrollBar>

using namespace clip::app;
using namespace clip::test;

namespace {

const QKeySequence quickDefault = defaultHotkey(Function::Quick), historyDefault = defaultHotkey(Function::History);
constexpr const char* waiting = "Нажмите сочетание…";

// The page in a program of its own, beside the real hotkeys of Clip.
class RealPage {
public:
    explicit RealPage(bool isWayland, const QByteArray& layouts = "us") : desktop(isWayland, {.hasShortcuts = true, .layouts = layouts}) { start(); }
    // Also instead of the one that runs.
    void start()
    {
        m_rows.clear();
        m_bytes.clear();
        m_isActive = false;
        qputenv("XDG_CURRENT_DESKTOP", desktop.isWayland ? "KDE" : "");
        qputenv("XDG_CONFIG_HOME", m_config.path().toUtf8());
        m_clip.reset();
        m_clip.emplace(thisProgram(), QStringList{"--hotkeys-page"});
        qunsetenv("XDG_CONFIG_HOME");
        qunsetenv("XDG_CURRENT_DESKTOP");
        if (desktop.isWayland) {
            QTest::qWait(300);
            desktop.kwin->activate("org.example.hotkey", 200);
        }
        REQUIRE(eventually([&] { return read(), m_isActive; }, 10'000));
        REQUIRE(shows("history", "Ctrl+Alt+H")); // the desktop has answered
    }
    void press(const QStringList& keys) { desktop.press(keys); }
    [[nodiscard]] bool shows(const QString& row, const QString& words)
    {
        const bool isShown = eventually([&] { return read(), m_rows.value(row) == words; }, 3'000);
        if (!isShown)
            UNSCOPED_INFO(row.toStdString() << " shows " << m_rows.value(row).toStdString());
        return isShown;
    }
    // What the hotkeys do when these keys are pressed.
    QStringList acts(const QStringList& keys)
    {
        read();
        m_pressed.clear();
        press(keys);
        QTest::qWait(300);
        read();
        return std::exchange(m_pressed, {});
    }

    Desktop desktop;

private:
    void read()
    {
        m_bytes += m_clip->output();
        for (qsizetype end; (end = m_bytes.indexOf('\n')) >= 0; m_bytes.remove(0, end + 1)) {
            const QString line = QString::fromUtf8(m_bytes.first(end));
            if (line == u"active")
                m_isActive = true;
            else if (line.startsWith("pressed "))
                m_pressed << line.sliced(8);
            else
                m_rows[line.section(": ", 0, 0)] = line.section(": ", 1);
        }
    }
    const QTemporaryDir m_config;
    std::optional<OtherProgram> m_clip;
    QByteArray m_bytes;
    QMap<QString, QString> m_rows;
    QStringList m_pressed;
    bool m_isActive = false;
};

// The page in the window of the settings, on a desktop that the test plays.
class PlayedPage : public SettingsTest {
public:
    explicit PlayedPage(Language spoken = Language::Russian, bool isDark = false)
    {
        language = spoken;
        scheme.set(isDark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
        others = &hotkeys;
    }
    ~PlayedPage() { page.reset(); }
    void open()
    {
        if (!service)
            SettingsTest::open();
        openSettings(SettingsPage::Hotkeys);
    }
    HotkeysPage* rows() const { return part<HotkeysPage>("hotkeysPage"); }
    template <class T = QWidget>
    T* part(const QString& name) const { return SettingsTest::part<T>(name.toUtf8()); }
    bool isThere(const QString& name) const
    {
        const auto* found = page->findChild<QWidget*>(name);
        return found && found->isVisible();
    }
    QString said(const QString& name) const { return isThere(name) ? part<QLabel>(name)->text() : QString(); }
    QString shown(const QString& row) const { return part<HotkeyField>(row + "Keys")->text(); }
    QStringList allShown() const
    {
        QStringList result;
        for (const auto* field : page->findChildren<HotkeyField*>())
            result << field->text();
        return result;
    }
    void enter(const QString& row, const QKeySequence& keys)
    {
        auto* field = part<HotkeyField>(row + "Keys");
        const QString isEntering = language == Language::Russian ? waiting : "Press the keys…";
        if (field->text() != isEntering)
            QTest::mouseClick(field, Qt::LeftButton);
        REQUIRE(field->text() == isEntering);
        tap(keys[0].key(), keys[0].keyboardModifiers());
    }
    static void tap(Qt::Key key, Qt::KeyboardModifiers held = {})
    {
        QWidget* const focused = QApplication::focusWidget();
        REQUIRE(focused);
        for (const auto type : {QEvent::KeyPress, QEvent::KeyRelease}) {
            QKeyEvent event(type, key, held);
            QApplication::sendEvent(focused, &event);
        }
    }
    void click(const QString& name) { QTest::mouseClick(part<QPushButton>(name), Qt::LeftButton); }
    // The next change of a setting cannot be written.
    void failSaving()
    {
        const QString folder = QFileInfo(settingsPath()).path();
        setMode(folder, 0500);
        values->setHotkeys({{Function::Quick, QKeySequence("Meta+B")}});
        setMode(folder, 0700);
        emit hotkeys.changed();
    }

    ChangeableHotkeys hotkeys{quickDefault, historyDefault};
};

} // namespace

TEST_CASE("Combination is entered")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    RealPage test(isWayland);
    CHECK(test.shows("quick", "Ctrl+Alt+V"));
    test.press({"space"});
    CHECK(test.shows("quick", waiting));
    // Keys that are still held: Win and B stay down for two seconds more.
    CHECK(test.acts({"down:meta", "wait:300", "down:b", "wait:2000", "up:b", "up:meta"}).isEmpty());
    for (const char* when : {"at once", "after a restart"}) {
        INFO(when);
        CHECK(test.shows("quick", "Win+B"));
        CHECK(test.acts({"meta+b"}) == QStringList{"quick"});
        CHECK(test.acts({"ctrl+alt+v"}).isEmpty());
        CHECK(test.acts({"ctrl+alt+h"}) == QStringList{"history"});
        test.start();
    }
    // What is held is shown.
    if (isWayland) {
        test.press({"space", "down:meta", "wait:300", "up:meta", "esc"}); // KWin lets go of all keys when clip-keys ends
    } else {
        test.press({"space", "down:meta"});
        CHECK(test.shows("quick", "Win+…"));
        test.press({"up:meta", "esc"});
    }
    CHECK(test.shows("quick", "Win+B"));
}

TEST_CASE("Combination is removed")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    RealPage test(isWayland);
    test.press({"space", "backspace"});
    for (int start = 0; start < 2; ++start) {
        CHECK(test.shows("quick", "Не задано"));
        CHECK(test.acts({"ctrl+alt+v"}).isEmpty());
        test.start();
    }
}

TEST_CASE("Combination entered with the Russian layout works")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    RealPage test(isWayland, "ru,us");
    const auto useLayouts = [&](const char* x11, uint plasma) {
        if (!isWayland) {
            REQUIRE(QProcess::execute("setxkbmap", {"-layout", x11}) == 0);
        } else {
            QDBusMessage call = QDBusMessage::createMethodCall("org.kde.keyboard", "/Layouts", "org.kde.KeyboardLayouts", "setLayout");
            const QDBusMessage answer = QDBusConnection::sessionBus().call(call << plasma);
            INFO(answer.errorMessage().toStdString());
            REQUIRE(answer.type() == QDBusMessage::ReplyMessage);
        }
        QTest::qWait(300);
    };
    useLayouts("ru,us", 0);
    for (const auto& [key, sign] : {std::pair("meta+slash", "/"), {"meta+grave", "`"}, {"meta+comma", ","}, {"meta+v", "V"}}) {
        INFO(sign);
        test.press({"space", key});
        CHECK(test.shows("quick", QString("Win+") + sign));
        if (!isWayland || *sign != '/') // Plasma compares signs, and that key gives a point
            CHECK(test.acts({key}) == QStringList{"quick"});
    }
    useLayouts("us,ru", 1);
    CHECK(test.acts({"meta+v"}) == QStringList{"quick"});
    if (!isWayland)
        useLayouts("us", 0);
}

TEST_CASE("Navigation keys as hotkeys on the page")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    RealPage test(isWayland, "ru,us");
    if (!isWayland)
        REQUIRE(QProcess::execute("setxkbmap", {"-layout", "ru,us"}) == 0);
    test.press({"space", "meta+insert"});
    for (int start = 0; start < 2; ++start) {
        CHECK(test.shows("quick", "Win+Ins"));
        CHECK(test.acts({"meta+insert"}) == QStringList{"quick"});
        CHECK(test.acts({"insert", "ctrl+insert", "meta+kp0"}).isEmpty());
        test.start();
    }
    if (!isWayland)
        REQUIRE(QProcess::execute("setxkbmap", {"-layout", "us"}) == 0);
}

TEST_CASE("Navigation key that is taken on the page")
{
    const bool isWayland = GENERATE(true, false); // KWin itself has it for the window
    INFO((isWayland ? "KWin" : "X11"));
    RealPage test(isWayland);
    std::optional<OtherProgram> other;
    if (!isWayland) {
        other.emplace(thisProgram(), QStringList{"--x11-hotkey", "Meta+PgUp"});
        other->waitForOutput();
        REQUIRE(other->output() == "has\n");
    }
    test.press({"space", "meta+pageup"});
    CHECK(test.shows("quick", waiting + QString(" | Win+PgUp уже занято") + (isWayland ? ": KWin, «Maximize Window»." : " другой программой или системой.")));
    test.press({"esc"});
    CHECK(test.shows("quick", "Ctrl+Alt+V | Win+PgUp уже занято" + QString(isWayland ? ": KWin, «Maximize Window»." : " другой программой или системой.")));
    CHECK(test.acts({"meta+pageup"}).isEmpty());
    CHECK(test.acts({"ctrl+alt+v"}) == QStringList{"quick"});
}

TEST_CASE("Page names who has a combination")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    RealPage test(isWayland);
    OtherProgram other(thisProgram(), isWayland ? QStringList{"--plasma-hotkey", "other", "Meta+B"} : QStringList{"--x11-hotkey", "Meta+B"});
    other.waitForOutput();
    test.press({"space", "meta+b"});
    CHECK(test.shows("quick", waiting + QString(" | Win+B уже занято") + (isWayland ? ": other, «Other action»." : " другой программой или системой.")));
    test.press({"ctrl+alt+h"});
    CHECK(test.shows("quick", waiting + QString(" | Ctrl+Alt+H уже занято: в Clip это «Открыть всю историю».")));
    CHECK_FALSE(other.output().contains("pressed"));
    test.press({"esc", "meta+b"});
    CHECK(eventually([&] { return other.output().contains("pressed"); }));
    CHECK(test.acts({"ctrl+alt+v"}) == QStringList{"quick"});
}

TEST_CASE("Hotkeys page with its defaults")
{
    PlayedPage test;
    test.hotkeys.present = GENERATE(Hotkeys::Kind::Plasma, Hotkeys::Kind::X11, Hotkeys::Kind::Gnome);
    const bool isGnome = test.hotkeys.present == Hotkeys::Kind::Gnome;
    test.open();
    CHECK(test.allShown() == (isGnome ? QStringList{"Ctrl+Alt+V", "Ctrl+Alt+H", "Не задано"} : QStringList{"Ctrl+Alt+V", "Ctrl+Alt+H", "Не задано", "Не задано"}));
    CHECK(test.said("plainOnGnome") == (isGnome ? u"Вставить без оформления можно в окне Clip: Shift+Enter." : u""));
    CHECK(test.isThere("whereElse") == (test.hotkeys.present != Hotkeys::Kind::X11));
    CHECK(test.said("impossible").isEmpty());
    for (const char* name : {"allToDefault", "quickToDefault", "historyToDefault", "pauseToDefault", "quickReason", "historyReason", "pauseReason"})
        CHECK_FALSE(test.isThere(name));
    test.values->setGeneral({.choosing = {.isPlain = true}});
    CHECK(test.said("plainOnGnome") == (isGnome ? u"Вставить без оформления можно в окне Clip: Enter." : u""));
}

TEST_CASE("Page where hotkeys cannot be had")
{
    PlayedPage test;
    const auto& [kind, words] = GENERATE(table<Hotkeys::Kind, const char*>({
        {Hotkeys::Kind::Gnome, "Для горячих клавиш нужно расширение Clip для GNOME. Пока его нет, назначьте в настройках GNOME команду clip --quick."},
        {Hotkeys::Kind::None, "На этом рабочем столе Clip не может задать сочетания сам. Назначьте в его настройках команду clip --quick."},
        {Hotkeys::Kind::Plasma, "Plasma пока не отвечает. Сочетания появятся здесь, как только она ответит."},
    }));
    test.hotkeys.present = kind;
    test.hotkeys.isPossible = false;
    test.open();
    CHECK(test.said("impossible") == words);
    for (const QPushButton* button : test.rows()->findChildren<QPushButton*>())
        CHECK_FALSE(button->isVisible());
    CHECK_FALSE(test.isThere("whereElse"));
    if (kind != Hotkeys::Kind::None) { // the extension is switched on, or Plasma answers, while the page is open
        test.hotkeys.isPossible = true;
        emit test.hotkeys.changed();
        CHECK(test.said("impossible").isEmpty());
        CHECK(test.isThere("quickKeys"));
    }
}

TEST_CASE("Refused combination")
{
    PlayedPage test;
    test.open();
    test.enter("quick", QKeySequence("Ctrl+Shift+V"));
    CHECK(test.said("quickReason") == u"Сочетание с Ctrl+Shift может переключить раскладку. Выберите другое.");
    CHECK(test.part("quickKeys")->accessibleDescription() == test.said("quickReason"));
    CHECK(test.shown("quick") == waiting);
    CHECK(test.hotkeys.applied == 0);
    test.enter("quick", QKeySequence("Meta+B"));
    CHECK(test.said("quickReason").isEmpty());
    CHECK(test.shown("quick") == u"Win+B");
    CHECK(test.hotkeys.has.value(Function::Quick) == QKeySequence("Meta+B"));
}

TEST_CASE("Ins without Win")
{
    PlayedPage test;
    test.open();
    for (const char* keys : {"Ins", "Ctrl+Alt+Ins", "Meta+Ctrl+Alt+Ins"}) {
        INFO(keys);
        test.enter("quick", QKeySequence("Ctrl+C")); // another line
        test.enter("quick", QKeySequence(keys));
        CHECK(test.said("quickReason") == u"Ins подойдёт с Win, Win+Shift, Win+Ctrl или Win+Alt.");
        CHECK(test.shown("quick") == waiting);
    }
    test.page->grab().save("hotkeys-insert-refused.png");
    test.hotkeys.denied = {{QKeySequence("Meta+PgUp"), {.isTaken = true, .owner = "KWin", .ownerFunction = "Развернуть окно"}}};
    test.enter("quick", QKeySequence("Meta+PgUp"));
    CHECK(test.said("quickReason") == u"Win+PgUp уже занято: KWin, «Развернуть окно».");
    test.page->grab().save("hotkeys-pgup-taken.png");
    test.enter("quick", QKeySequence("Meta+Ins"));
    CHECK(test.said("quickReason").isEmpty());
    CHECK(test.shown("quick") == u"Win+Ins");
    test.page->grab().save("hotkeys-insert-set.png");
}

TEST_CASE("Navigation keys only enter")
{
    PlayedPage test;
    test.open();
    test.page->resize(test.scheme.look().px(760), test.scheme.look().px(400));
    auto* bar = test.part<QScrollArea>("page")->verticalScrollBar();
    REQUIRE(eventually([&] { return bar->maximum() > 20; }));
    QTest::mouseClick(test.part("quickKeys"), Qt::LeftButton);
    bar->setValue(10);
    for (const Qt::Key key : {Qt::Key_Delete, Qt::Key_Home, Qt::Key_End, Qt::Key_PageUp, Qt::Key_PageDown, Qt::Key_Insert}) {
        INFO(QKeySequence(key).toString().toStdString());
        PlayedPage::tap(key);
        CHECK(bar->value() == 10);
        CHECK(QApplication::focusWidget() == test.part("quickKeys"));
        CHECK(test.shown("quick") == waiting);
        CHECK(test.said("quickReason").startsWith(QKeySequence(key).toString() + " подойдёт с Win"));
    }
    CHECK(test.hotkeys.applied == 0);
}

TEST_CASE("Reasons below a row")
{
    PlayedPage test;
    const QKeySequence wanted("Meta+B");
    SECTION("the last attempt")
    {
        test.open();
        test.hotkeys.denied = {{wanted, Refused()}};
        test.enter("quick", wanted);
        CHECK(test.said("quickReason") == u"Задать Win+B не удалось. Осталось прежнее сочетание.");
        CHECK(test.shown("quick") == waiting);
        PlayedPage::tap(Qt::Key_Escape);
        CHECK(test.shown("quick") == u"Ctrl+Alt+V");
        CHECK(test.hotkeys.has.value(Function::Quick) == quickDefault);
        // It outlives the page, and counts more than what is the matter now.
        for (const SettingsPage other : {SettingsPage::Privacy, SettingsPage::General}) {
            test.page->showPage(other);
            CHECK_FALSE(test.isThere("quickKeys"));
            test.page->showPage(SettingsPage::Hotkeys);
            CHECK(test.said("quickReason").startsWith("Задать Win+B не удалось."));
        }
        test.wording->setLanguage(Language::English);
        CHECK(eventually([&] { return test.said("quickReason") == u"Win+B could not be set. The combination of before stays."; }));
        test.wording->setLanguage(Language::Russian);
        CHECK(eventually([&] { return test.said("quickReason").startsWith("Задать Win+B не удалось."); }));
        test.hotkeys.shared = {{Function::Quick, "Other"}};
        emit test.hotkeys.changed();
        CHECK(test.said("quickReason").startsWith("Задать Win+B не удалось."));
        CHECK(test.part("quickKeys")->accessibleDescription() == test.said("quickReason"));
        test.hotkeys.denied.clear();
        test.enter("quick", wanted);
        CHECK(test.said("quickReason") == u"Win+B есть и у программы «Other». Сработает только одно из двух.");
        // It is forgotten when the window closes.
        test.enter("history", QKeySequence("B"));
        CHECK_FALSE(test.said("historyReason").isEmpty());
        test.page->close();
        test.page->showPage(SettingsPage::General);
        test.page->showPage(SettingsPage::Hotkeys);
        test.page->show();
        CHECK(test.said("historyReason").isEmpty());
    }
    SECTION("removing fails")
    {
        test.open();
        test.hotkeys.denied = {{QKeySequence(), Refused()}};
        QTest::mouseClick(test.part("quickKeys"), Qt::LeftButton);
        PlayedPage::tap(Qt::Key_Backspace);
        CHECK(test.said("quickReason") == u"Убрать сочетание не удалось. Осталось прежнее.");
        CHECK(test.hotkeys.has.value(Function::Quick) == quickDefault);
    }
    SECTION("what an attempt has met is no longer so")
    {
        test.open();
        test.enter("quick", historyDefault);
        CHECK(test.said("quickReason") == u"Ctrl+Alt+H уже занято: в Clip это «Открыть всю историю».");
        test.enter("history", QKeySequence("Meta+H"));
        CHECK(test.said("quickReason").isEmpty());
        // In the desktop's settings the user has set the one that failed here.
        test.hotkeys.denied = {{wanted, Refused()}};
        test.enter("quick", wanted);
        CHECK_FALSE(test.said("quickReason").isEmpty());
        PlayedPage::tap(Qt::Key_Escape);
        test.hotkeys.has[Function::Quick] = wanted;
        emit test.hotkeys.changed();
        CHECK(test.shown("quick") == u"Win+B");
        CHECK(test.said("quickReason").isEmpty());
    }
    SECTION("the answer to an earlier attempt comes while a later one waits")
    {
        test.open();
        test.hotkeys.denied = {{QKeySequence("Meta+A"), Refused()}};
        test.hotkeys.late = [] {};
        const auto answer = [&] { std::exchange(*test.hotkeys.late, [] {})(); };
        test.enter("quick", QKeySequence("Meta+A"));
        test.part("historyKeys")->setFocus();
        test.enter("quick", wanted);
        answer(); // refused, so what was before is set again
        answer();
        CHECK(test.shown("quick") == u"Win+B"); // still waits for the second answer
        answer();
        CHECK(test.shown("quick") == u"Win+B");
        CHECK(test.said("quickReason").isEmpty());
        test.enter("quick", QKeySequence("Meta+C")); // it is free for another one
    }
    SECTION("taken now")
    {
        test.hotkeys.refused = {{Function::Quick, {.isTaken = true, .owner = "Other"}}, {Function::History, {.isTaken = true}}};
        test.hotkeys.has[Function::Pause] = quickDefault;
        test.hotkeys.refused[Function::Pause] = {.isTaken = true, .holder = Function::Quick};
        test.open();
        CHECK(test.said("quickReason") == u"Ctrl+Alt+V сейчас не работает: занято программой «Other».");
        CHECK(test.said("historyReason") == u"Ctrl+Alt+H сейчас не работает: занято другой программой.");
        CHECK(test.said("pauseReason") == u"Ctrl+Alt+V уже занято: в Clip это «Быстрая вставка».");
        CHECK(test.shown("quick") == u"Ctrl+Alt+V");
        CHECK(test.isThere("pauseToDefault"));
        CHECK_FALSE(test.isThere("quickToDefault"));
    }
    SECTION("the answer comes when the page has gone")
    {
        test.open();
        test.hotkeys.late = [] {};
        test.enter("quick", wanted);
        CHECK(test.shown("quick") == u"Win+B");
        test.page->build();
        (*std::exchange(test.hotkeys.late, std::nullopt))();
        CHECK(test.shown("quick") == u"Win+B");
        CHECK(test.said("quickReason").isEmpty());
    }
}

TEST_CASE("Page follows what the desktop's settings change")
{
    PlayedPage test;
    test.open();
    test.hotkeys.has[Function::Quick] = QKeySequence("Ctrl+Shift+B");
    emit test.hotkeys.changed();
    CHECK(test.shown("quick") == u"Ctrl+Shift+B");
    CHECK(test.part("quickToDefault")->toolTip() == u"Вернуть Ctrl+Alt+V");
    test.hotkeys.has[Function::Quick] = {};
    emit test.hotkeys.changed();
    CHECK(test.shown("quick") == u"Не задано");
}

TEST_CASE("Defaults are put back on the page")
{
    PlayedPage test;
    test.hotkeys.has = {{Function::Quick, historyDefault}, {Function::History, quickDefault}, {Function::Plain, {}}, {Function::Pause, QKeySequence("Meta+P")}};
    test.open();
    CHECK(test.part("pauseToDefault")->toolTip() == u"Вернуть «не задано»");
    SECTION("all")
    {
        test.click("allToDefault");
        CHECK(test.allShown() == QStringList{"Ctrl+Alt+V", "Ctrl+Alt+H", "Не задано", "Не задано"});
        for (const char* name : {"allToDefault", "quickToDefault", "historyToDefault", "plainToDefault", "pauseToDefault", "quickReason"})
            CHECK_FALSE(test.isThere(name));
    }
    SECTION("one")
    {
        test.click("pauseToDefault");
        CHECK(test.shown("pause") == u"Не задано");
        test.click("quickToDefault"); // which the other window has
        CHECK(test.said("quickReason") == u"Ctrl+Alt+V уже занято: в Clip это «Открыть всю историю».");
        CHECK(test.shown("quick") == u"Ctrl+Alt+H");
    }
    SECTION("one of them is taken meanwhile")
    {
        test.hotkeys.has = {{Function::Quick, historyDefault}, {Function::History, QKeySequence("Meta+B")}, {Function::Plain, {}}, {Function::Pause, {}}};
        test.hotkeys.denied = {{quickDefault, {.isTaken = true, .owner = "Other", .ownerFunction = "Some action"}}};
        test.click("allToDefault");
        CHECK(test.shown("quick") == u"Ctrl+Alt+H");
        CHECK(test.shown("history") == u"Win+B");
        CHECK(test.said("quickReason") == u"Ctrl+Alt+V уже занято: Other, «Some action».");
        CHECK(test.said("historyReason") == u"Ctrl+Alt+H уже занято: в Clip это «Быстрая вставка».");
    }
}

TEST_CASE("Combination that cannot be saved")
{
    PlayedPage test;
    test.open();
    CHECK(test.said("notSaved").isEmpty());
    test.failSaving();
    CHECK(test.said("notSaved") == u"Настройки не удалось сохранить. Они действуют, пока Clip работает.");
}

TEST_CASE("Keys in the window follow the choices")
{
    PlayedPage test;
    test.open();
    const auto says = [&](const QString& enter, const QString& shiftEnter) {
        CHECK(test.said("enterDoes") == enter);
        CHECK(test.said("shiftEnterDoes") == shiftEnter);
        CHECK(test.said("pinDoes") == u"Закрепить");
    };
    says("Вставить выбранную запись", "Вставить без оформления");
    test.values->setGeneral({.choosing = {.pastes = false}});
    says("Скопировать выбранную запись", "Скопировать без оформления");
    test.values->setGeneral({.choosing = {.pastes = false, .isPlain = true}});
    says("Скопировать без оформления", "Скопировать с оформлением");
    test.values->setGeneral({.choosing = {.isPlain = true}});
    says("Вставить без оформления", "Вставить с оформлением");
}

TEST_CASE("Hotkeys page with the keyboard alone")
{
    PlayedPage test;
    test.hotkeys.has[Function::Pause] = QKeySequence("Meta+P");
    test.open();
    for (const char* item : {"hotkeysItem", "privacyItem", "appearanceItem"}) {
        CHECK(QApplication::focusWidget() == test.part(item));
        PlayedPage::tap(Qt::Key_Tab);
    }
    QRect last;
    for (const auto& [name, spoken] : {std::pair("quickKeys", "Быстрая вставка: Ctrl+Alt+V"), {"historyKeys", "Открыть всю историю: Ctrl+Alt+H"},
                                       {"plainKeys", "Вставить без оформления: Не задано"},
                                       {"pauseToDefault", "Приостановить или возобновить запись: Вернуть «не задано»"},
                                       {"pauseKeys", "Приостановить или возобновить запись: Win+P"}, {"allToDefault", "Вернуть стандартные сочетания"}}) {
        INFO(name);
        QWidget* const control = test.part(name);
        REQUIRE(QApplication::focusWidget() == control);
        const QRect place(control->mapTo(test.rows(), QPoint()), control->size());
        CHECK((last.isNull() || place.top() > last.bottom() || place.left() > last.right()));
        last = place;
        const auto* ring = test.page->findChild<FocusRing*>();
        CHECK(eventually([&] { return ring->isVisible() && ring->geometry().contains(QRect(control->mapTo(test.page.get(), QPoint()), control->size())); }));
        CHECK(QAccessible::queryAccessibleInterface(control)->text(QAccessible::Name) == spoken);
        QTest::keyClick(control, Qt::Key_Tab);
    }
    CHECK(QApplication::focusWidget() == test.part("generalItem"));

    test.part("quickKeys")->setFocus();
    PlayedPage::tap(Qt::Key_Space);
    PlayedPage::tap(Qt::Key_B, Qt::MetaModifier);
    CHECK(test.shown("quick") == u"Win+B");
    PlayedPage::tap(Qt::Key_Return);
    PlayedPage::tap(Qt::Key_Backspace);
    CHECK(test.shown("quick") == u"Не задано");
    CHECK(QApplication::focusWidget() == test.part("quickKeys"));
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Backtab, Qt::ShiftModifier);
    REQUIRE(QApplication::focusWidget() == test.part("quickToDefault"));
    PlayedPage::tap(Qt::Key_Space);
    CHECK(test.shown("quick") == u"Ctrl+Alt+V");
    CHECK(QApplication::focusWidget() == test.part("quickKeys")); // the button has gone
    // Esc ends entering first, and then closes the window.
    PlayedPage::tap(Qt::Key_Space);
    PlayedPage::tap(Qt::Key_Escape);
    CHECK(test.page->isVisible());
    PlayedPage::tap(Qt::Key_Escape);
    CHECK_FALSE(test.page->isVisible());
}

TEST_CASE("Hotkeys page in both languages and themes")
{
    const QFont before = QApplication::font();
    const auto restore = qScopeGuard([&] { QApplication::setFont(before); });
    QFont font = before;
    font.setPixelSize(GENERATE(15, 30));
    QApplication::setFont(font);
    const Language language = GENERATE(Language::Russian, Language::English);
    const bool isDark = GENERATE(false, true);
    const auto kind = GENERATE(Hotkeys::Kind::Plasma, Hotkeys::Kind::Gnome);
    CAPTURE(font.pixelSize(), language == Language::Russian, isDark, kind == Hotkeys::Kind::Gnome);
    PlayedPage test(language, isDark);
    test.hotkeys.present = kind;
    const auto save = [&](const QString& what) { // for people to look at
        QTest::qWait(100);
        test.page->grab().save(QString("hotkeys-%1-%2-%3-%4-%5.png").arg(what, kind == Hotkeys::Kind::Gnome ? "gnome" : "plasma",
                                language == Language::Russian ? "ru" : "en", isDark ? "dark" : "light").arg(font.pixelSize()));
    };
    test.open();
    save("page");
    // The smallest window with a line below each row, and everything else that can appear.
    const bool hasPlain = kind != Hotkeys::Kind::Gnome;
    const QKeySequence denied("Meta+Ctrl+Alt+P");
    test.hotkeys.denied = {{denied, {.isTaken = true, .owner = "KDE Plasma Workspace", .ownerFunction = "Switch the power profile"}}};
    test.hotkeys.has = {{Function::Quick, QKeySequence("Meta+Ctrl+Alt+V")}, {Function::History, QKeySequence("Meta+Ctrl+Alt+\\")},
                        {Function::Plain, QKeySequence("Meta+Shift+F12")}, {Function::Pause, QKeySequence("Meta+Ctrl+Alt+M")}};
    emit test.hotkeys.changed();
    test.enter("pause", denied);
    PlayedPage::tap(Qt::Key_Escape);
    if (hasPlain) {
        test.enter("plain", QKeySequence("Ctrl+Shift+V"));
        PlayedPage::tap(Qt::Key_Escape);
    }
    test.hotkeys.refused = {{Function::Quick, {.isTaken = true, .owner = "KDE Plasma Workspace"}}};
    test.hotkeys.shared = {{Function::History, "KDE Plasma Workspace"}};
    test.values->setGeneral({.choosing = {.pastes = false, .isPlain = true}});
    test.failSaving();
    test.page->resize(test.scheme.look().px(760), test.scheme.look().px(480)); // on a screen that has room for it
    QStringList rows{"quick", "history", "pause"};
    if (hasPlain)
        rows << "plain";
    for (const QString& row : rows)
        CHECK_FALSE(test.said(row + "Reason").isEmpty());
    QTest::qWait(100);
    CHECK_FALSE(test.said("notSaved").isEmpty());
    checkLook(test.page.get());
    const auto* scroll = test.part<QScrollArea>("page");
    for (const auto* field : test.page->findChildren<HotkeyField*>()) {
        INFO(field->text().toStdString());
        CHECK(field->width() >= field->sizeHint().width());
        CHECK(field->height() >= field->sizeHint().height());
        CHECK(field->parentWidget()->rect().contains(field->geometry()));
    }
    CHECK(test.rows()->width() <= scroll->viewport()->width()); // it only scrolls down
    save("everything");
    auto* bar = scroll->verticalScrollBar();
    CHECK(bar->maximum() > 0);
    bar->setValue(bar->maximum());
    CHECK(test.rows()->mapTo(scroll->viewport(), QPoint(0, test.rows()->height())).y() <= scroll->viewport()->height());
    save("end");
}
