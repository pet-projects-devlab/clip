#include "general_page.hpp"
#include "played_paste.hpp"
#include "recording_window_fixture.hpp"

#include <QAccessible>
#include <QMenu>
#include <QVBoxLayout>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

class ChosenHotkeys : public Hotkeys {
public:
    Kind kind() const override { return present; }
    HotkeyState state(Function function) const override { return function == Function::Quick ? quick : history; }
    void set(const HotkeyState& forQuick, const HotkeyState& forHistory)
    {
        quick = forQuick;
        history = forHistory;
        emit changed();
    }

    Kind present = Kind::Plasma;
    HotkeyState quick{.works = defaultHotkey(Function::Quick), .isTaken = false, .owner = {}};
    HotkeyState history{.works = defaultHotkey(Function::History), .isTaken = false, .owner = {}};
};

const HotkeyState noKeys;
const HotkeyState takenKeys{.works = {}, .isTaken = true, .owner = "Other"};

const QByteArray entry = "[Desktop Entry]\nType=Application\nName=Clip\nExec=/usr/bin/clip --background\n";

// The page alone in a window.
class GeneralTest : public RecordingWindow {
    const QTemporaryDir m_folder; // before what uses it

public:
    explicit GeneralTest(bool hasEntry = true)
    {
        if (hasEntry)
            write(systemFolder(), entry);
        values = std::make_unique<Settings>(configFolder() + "/clip.conf");
    }
    ~GeneralTest() { host.reset(); }

    QString configFolder() const { return m_folder.path() + "/config"; }
    QString userFolder() const { return m_folder.path() + "/user"; }
    QString systemFolder() const { return m_folder.path() + "/system"; }
    static QString in(const QString& folder) { return folder + "/org.clip.Clip.desktop"; }
    static void write(const QString& folder, const QByteArray& bytes)
    {
        REQUIRE(QDir().mkpath(folder));
        QFile file(in(folder));
        REQUIRE(file.open(QIODevice::WriteOnly));
        REQUIRE(file.write(bytes) == bytes.size());
    }

    void openPage()
    {
        const Look look(false, QApplication::font());
        host = std::make_unique<QWidget>();
        auto* rows = new QVBoxLayout(host.get());
        rows->setContentsMargins(0, 0, 0, 0);
        rows->addWidget(new GeneralPage({.settings = *values, .autostart = autostart, .hotkeys = hotkeys, .recording = recording.get(),
                                         .paste = paste, .isGnome = isGnome, .isPlasmaWayland = isPlasmaWayland, .desktop = "KDE Plasma, Wayland"},
                                        Wording(language), look));
        new FocusRing(host.get());
        host->setPalette(paletteOf(look.colours()));
        applyLook(host.get(), look);
        host->resize(750, 640);
        activate();
    }
    void activate()
    {
        host->show();
        host->activateWindow();
        REQUIRE(QTest::qWaitForWindowActive(host.get()));
    }
    template <class T = QWidget>
    T* part(const char* name) const
    {
        T* found = host->findChild<T*>(QString::fromLatin1(name));
        if (!found)
            FAIL("no part " << name);
        return found;
    }
    QString said(const char* name) const
    {
        const auto* label = part<QLabel>(name);
        return label->isVisible() ? label->text() : QString();
    }
    void turn(const char* name) { QTest::mouseClick(part<Switch>(name), Qt::LeftButton); }
    bool isOn(const char* name) const { return part<Switch>(name)->isChecked(); }

    ChosenHotkeys hotkeys;
    const Autostart autostart{userFolder(), {systemFolder()}};
    PlayedPasteDesktop paste;
    bool isGnome = false, isPlasmaWayland = true;
    std::unique_ptr<Settings> values;
    std::unique_ptr<QWidget> host;

};

} // namespace

TEST_CASE("Ways without the icon are true")
{
    GeneralTest test;
    test.openPage();
    const QString inWindow = " Приостановить запись и завершить Clip можно в его окне.";
    const QString both = "Без значка Clip открывается сочетанием Ctrl+Alt+H и из меню приложений." + inWindow;
    const HotkeyState quick = test.hotkeys.quick, history = test.hotkeys.history;
    CHECK(test.said("trayWays") == both);
    // While the page is open one is given up, then the other is taken, then both work again.
    test.hotkeys.set(quick, noKeys);
    CHECK(test.said("trayWays") == "Без значка сочетание Ctrl+Alt+V открывает быструю вставку, а меню приложений — окно Clip." + inWindow);
    test.hotkeys.set(takenKeys, noKeys);
    CHECK(test.said("trayWays") == "Без значка Clip открывается из меню приложений." + inWindow);
    test.hotkeys.set(noKeys, history);
    CHECK(test.said("trayWays") == both);

    test.turn("trayIcon");
    CHECK_FALSE(test.values->general().hasTray);
    CHECK(test.said("trayWays") == both);
    test.turn("trayIcon");
    CHECK(test.values->general().hasTray);
}

TEST_CASE("Icon on GNOME")
{
    GeneralTest test;
    test.isGnome = GENERATE(false, true);
    test.openPage();
    CHECK(test.said("trayWays").contains("В GNOME для значка нужно расширение AppIndicator. В Ubuntu оно уже есть.") == test.isGnome);
}

TEST_CASE("General page with the keyboard alone")
{
    GeneralTest test;
    test.openPage();
    const auto press = [](Qt::Key key) { QTest::keyClick(QApplication::focusWidget(), key); };
    const auto isOn = [&](const char* name) { return QAccessible::queryAccessibleInterface(test.part(name))->state().checked == 1; };
    test.part("autostart")->setFocus();
    int lowest = -1;
    for (const char* name : {"autostart", "trayIcon", "choice", "formatting"}) {
        CAPTURE(name);
        QWidget* const control = test.part(name);
        REQUIRE(QApplication::focusWidget() == control);
        const int top = control->mapTo(test.host.get(), QPoint()).y();
        CHECK(top > lowest);
        lowest = top;
        const auto* ring = test.host->findChild<FocusRing*>();
        CHECK(eventually([&] { return ring->isVisible() && ring->geometry().contains(QRect(control->mapTo(test.host.get(), QPoint()), control->size())); }));
        QAccessibleInterface* const reading = QAccessible::queryAccessibleInterface(control);
        CHECK_FALSE(reading->text(QAccessible::Name).isEmpty());
        if (name != QByteArray("choice")) {
            CHECK(reading->role() == QAccessible::CheckBox);
            const bool before = isOn(name);
            press(Qt::Key_Space);
            CHECK(isOn(name) == !before);
        } else {
            CHECK(reading->text(QAccessible::Name) == u"Сразу вставлять");
            CHECK(reading->text(QAccessible::Description) == u"После выбора записи");
            press(Qt::Key_Space);
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            REQUIRE(menu);
            QTest::keyClick(menu, Qt::Key_Down);
            QTest::keyClick(menu, Qt::Key_Return);
            CHECK(reading->text(QAccessible::Name) == u"Только копировать");
            REQUIRE(eventually([&] { return test.host->isActiveWindow() && QApplication::focusWidget() == control; }));
        }
        press(Qt::Key_Tab);
    }
    CHECK((test.values->general() == General{.hasTray = false, .choosing = {.pastes = false, .isPlain = true}}));
    CHECK(test.autostart.state() == Autostart::State::Off);
    CHECK(test.said("choiceHint") == u"Clip скопирует запись и назовёт клавиши для вставки.");
}

TEST_CASE("Autostart switch on the page")
{
    SECTION("Autostart is switched off and on")
    {
        GeneralTest test;
        test.openPage();
        CHECK(test.isOn("autostart"));
        test.turn("autostart");
        CHECK_FALSE(test.isOn("autostart"));
        CHECK(bytesOf(test.in(test.userFolder())).contains("Hidden=true"));
        test.turn("autostart");
        CHECK(test.isOn("autostart"));
        CHECK_FALSE(QFileInfo::exists(test.in(test.userFolder())));
        CHECK(test.said("autostartHint").isEmpty());
    }
    SECTION("Own autostart file is kept")
    {
        GeneralTest test;
        test.write(test.userFolder(), "# mine\n" + entry + "X-Mine=1\n");
        test.openPage();
        CHECK(test.isOn("autostart"));
        test.turn("autostart");
        CHECK(bytesOf(test.in(test.userFolder())) == "# mine\n" + entry + "X-Mine=1\nHidden=true\n");
        test.turn("autostart");
        CHECK(bytesOf(test.in(test.userFolder())) == "# mine\n" + entry + "X-Mine=1\nHidden=false\n");
    }
    SECTION("Autostart changed outside Clip")
    {
        for (const char* line : {"Hidden=true\n", "X-GNOME-Autostart-enabled=false\n"}) {
            GeneralTest test;
            test.openPage();
            QWidget other;
            other.show();
            other.activateWindow();
            REQUIRE(QTest::qWaitForWindowActive(&other));
            test.write(test.userFolder(), entry + line);
            CHECK(test.isOn("autostart"));
            test.activate();
            CHECK(eventually([&] { return !test.isOn("autostart"); }));
            test.turn("autostart");
            CHECK(test.isOn("autostart"));
            CHECK(test.autostart.state() == Autostart::State::On);
        }
    }
    SECTION("Clip without an autostart entry")
    {
        GeneralTest test(false);
        test.openPage();
        CHECK_FALSE(test.isOn("autostart"));
        CHECK_FALSE(test.part("autostart")->isEnabled());
        CHECK(test.said("autostartHint") == u"Clip установлен без записи для автозапуска.");

        test.write(test.userFolder(), entry);
        test.host->hide();
        test.activate();
        CHECK(eventually([&] { return test.isOn("autostart"); }));
        CHECK(test.part("autostart")->isEnabled());
        CHECK(test.said("autostartHint").isEmpty());
    }
    SECTION("Autostart cannot be written")
    {
        GeneralTest test;
        test.openPage();
        REQUIRE(QDir().mkpath(test.userFolder()));
        setMode(test.userFolder(), 0500);
        test.turn("autostart");
        CHECK(test.isOn("autostart"));
        CHECK(test.said("autostartFailed").startsWith("Не удалось изменить автозапуск: "));
        CHECK(test.said("autostartFailed").size() > 40);
        setMode(test.userFolder(), 0700);
        test.turn("autostart");
        CHECK_FALSE(test.isOn("autostart"));
        CHECK(test.said("autostartFailed").isEmpty());
    }
}

TEST_CASE("Facts about this computer")
{
    GeneralTest test;
    test.open();
    test.openPage(); // the recorder has not said anything yet
    const auto says = [&](const char* name, const QString& words) {
        INFO("wanted: " << words.toStdString() << "; said: " << test.said(name).toStdString());
        const bool isSaid = eventually([&] { return test.said(name) == words; }, 1'000);
        CHECK(isSaid);
    };
    CHECK(test.said("desktop") == u"KDE Plasma, Wayland");
    SECTION("recording")
    {
        test.connectRecorder();
        says("recordingFact", "Запись истории: работает.");
        test.recording->setPaused(true);
        says("recordingFact", "Запись истории: приостановлена.");
        test.recording->setPaused(false);
        says("recordingFact", "Запись истории: работает.");
        test.service->failNext(StoreError::DiskFull, 1'000);
        test.copy("text");
        says("recordingFact", "Запись истории: не работает: на диске нет места.");
        test.service->failNext(StoreError::DiskFull, 0);
        says("recordingFact", "Запись истории: работает.");
        test.recorder->send(handover::State{handover::RecorderState::Unsupported, {}});
        says("recordingFact", "Запись истории: на этом рабочем столе не поддерживается.");
    }
    SECTION("hotkeys")
    {
        const HotkeyState quick = test.hotkeys.quick, history = test.hotkeys.history;
        says("hotkeysFact", "Горячие клавиши: работают.");
        test.hotkeys.set(takenKeys, history);
        says("hotkeysFact", "Горячие клавиши: занято Ctrl+Alt+V.");
        test.hotkeys.set(takenKeys, takenKeys);
        says("hotkeysFact", "Горячие клавиши: занято Ctrl+Alt+V, Ctrl+Alt+H.");
        test.hotkeys.set(noKeys, noKeys);
        says("hotkeysFact", "Горячие клавиши: не заданы.");
        test.hotkeys.set(quick, noKeys);
        says("hotkeysFact", "Горячие клавиши: работают.");
        test.hotkeys.present = Hotkeys::Kind::None;
        test.hotkeys.set(noKeys, noKeys);
        says("hotkeysFact", "Горячие клавиши: на этом рабочем столе недоступны.");
    }
    SECTION("pasting")
    {
        const auto change = [&](PasteDesktop::Access access) {
            test.paste.where = access;
            test.paste.tellChange();
        };
        says("pasteFact", "Вставка в программы: работает.");
        change(PasteDesktop::Access::Pending);
        says("pasteFact", "Вставка в программы: проверяется.");
        change(PasteDesktop::Access::Refused);
        says("pasteFact", "Вставка в программы: рабочий стол её не разрешает, Clip копирует.");
        change(PasteDesktop::Access::None); // built for another Qt
        says("pasteFact", "Вставка в программы: нужен новый пакет Clip, пока Clip копирует.");
        test.isPlasmaWayland = false;
        test.openPage();
        says("pasteFact", "Вставка в программы: на этом рабочем столе недоступна, Clip копирует.");
        change(PasteDesktop::Access::Ready);
        says("pasteFact", "Вставка в программы: работает.");
    }
}

TEST_CASE("Recording that is starting is named on the page")
{
    qputenv("XDG_CURRENT_DESKTOP", "GNOME");
    qputenv("WAYLAND_DISPLAY", "wayland-0");
    const auto restore = qScopeGuard([] {
        qunsetenv("XDG_CURRENT_DESKTOP");
        qunsetenv("WAYLAND_DISPLAY");
    });
    GeneralTest test;
    test.settings.extension = {.holdMs = 60'000, .silenceMs = 60'000, .askMs = 60'000};
    test.open();
    test.connectRecorder(handover::RecorderState::NotWorking);
    test.recorder->send(handover::State{handover::RecorderState::NotWorking, QStringLiteral("waiting-for-extension")});
    REQUIRE(eventually([&] { return test.recording->state() == Recording::State::Starting; }));
    test.openPage();
    CHECK(test.said("recordingFact") == u"Запись истории: запускается.");
}

TEST_CASE("Choice on the page that cannot be saved")
{
    GeneralTest test;
    test.openPage();
    CHECK(test.said("notSaved").isEmpty());
    REQUIRE(QDir().mkpath(test.configFolder()));
    setMode(test.configFolder(), 0500);
    test.turn("formatting");
    CHECK(test.isOn("formatting"));
    CHECK(test.said("notSaved") == u"Настройки не удалось сохранить. Они действуют, пока Clip работает.");
    setMode(test.configFolder(), 0700);
    test.turn("trayIcon");
    CHECK(test.said("notSaved").isEmpty());
    CHECK((Settings(test.configFolder() + "/clip.conf").general() == General{.hasTray = false, .choosing = {.isPlain = true}}));
}

TEST_CASE("Names of the desktops")
{
    CHECK(desktopName("KDE", true) == u"KDE Plasma, Wayland");
    CHECK(desktopName("KDE", false) == u"KDE Plasma, X11");
    CHECK(desktopName("ubuntu:GNOME", true) == u"GNOME, Wayland");
    CHECK(desktopName("XFCE:Other", false) == u"XFCE, X11");
    CHECK(desktopName("", false) == u"X11");
}
