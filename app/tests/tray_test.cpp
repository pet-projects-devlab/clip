#include "tray.hpp"

#include "helpers.hpp"
#include "played_gnome.hpp"
#include "program.hpp"
#include "recording_window_fixture.hpp"

#include <QDBusArgument>
#include <QDBusConnectionInterface>
#include <QDBusContext>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QMutex>
#include <QPainter>
#include <QThread>
#include <QtEndian>

#include <csignal>

using namespace clip;
using namespace clip::app;
using namespace clip::handover;
using namespace clip::test;

namespace {

const QString trayName = QStringLiteral("org.kde.StatusNotifierWatcher");

// The service of a desktop's tray, in a thread of its own because Qt asks it and waits.
class Watcher : public QObject, protected QDBusContext {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.StatusNotifierWatcher")
    Q_PROPERTY(bool IsStatusNotifierHostRegistered READ hasHost)
    Q_PROPERTY(int ProtocolVersion READ version)
public:
    bool hasHost() const { return isHostThere; }
    int version() const { return 0; }
    QStringList items()
    {
        const QMutexLocker lock(&m_mutex);
        return m_items;
    }

    std::atomic<bool> isHostThere = true;

public slots:
    void RegisterStatusNotifierItem(const QString& service)
    {
        const QMutexLocker lock(&m_mutex);
        m_items << (service.startsWith(u'/') ? message().service() : service);
    }

signals:
    void StatusNotifierHostRegistered();

private:
    QMutex m_mutex;
    QStringList m_items;
};

// An answer without blocking this thread, because the asked one may live in it.
QList<QVariant> ask(const QString& service, const QString& path, const QString& interface, const QString& method, const QList<QVariant>& arguments = {})
{
    QDBusMessage call = QDBusMessage::createMethodCall(service, path, interface, method);
    call.setArguments(arguments);
    const QDBusPendingCallWatcher answer(QDBusConnection::sessionBus().asyncCall(call));
    REQUIRE(eventually([&] { return answer.isFinished(); }));
    INFO(answer.error().message().toStdString());
    REQUIRE_FALSE(answer.isError());
    return answer.reply().arguments();
}

struct Item {
    int id = 0;
    QString text;
    bool isEnabled = true;
    bool isSeparator = false;
};

QList<Item> itemsOf(const QDBusArgument& layout)
{
    QList<Item> items;
    const auto read = [&items](auto&& self, const QDBusArgument& from) -> void {
        Item item;
        QVariantMap properties;
        from.beginStructure();
        from >> item.id >> properties;
        item.text = properties.value("label").toString();
        item.isEnabled = properties.value("enabled", true).toBool();
        item.isSeparator = properties.value("type").toString() == u"separator";
        if (item.id != 0)
            items << item;
        from.beginArray();
        while (!from.atEnd()) {
            QDBusVariant child;
            from >> child;
            self(self, child.variant().value<QDBusArgument>());
        }
        from.endArray();
        from.endStructure();
    };
    read(read, layout);
    return items;
}

// The tray of a desktop, as far as Clip sees it.
class PlayedTray {
public:
    explicit PlayedTray(bool hasHost = true) : m_bus(QDBusConnection::connectToBus(QDBusConnection::SessionBus, name()))
    {
        m_watcher.isHostThere = hasHost;
        REQUIRE(m_bus.registerObject("/StatusNotifierWatcher", &m_watcher, QDBusConnection::ExportAllContents));
        m_watcher.moveToThread(&m_thread); // with what the line above has given it
        m_thread.start();
        REQUIRE(m_bus.registerService(trayName));
    }
    ~PlayedTray()
    {
        m_bus.unregisterService(trayName);
        m_bus.unregisterObject("/StatusNotifierWatcher");
        m_thread.quit();
        m_thread.wait();
        QDBusConnection::disconnectFromBus(m_bus.name());
    }
    void hostAppears()
    {
        m_watcher.isHostThere = true;
        QMetaObject::invokeMethod(&m_watcher, &Watcher::StatusNotifierHostRegistered);
    }
    QStringList items() { return m_watcher.items(); }
    [[nodiscard]] bool hasIcon()
    {
        return eventually([&] { return !items().isEmpty(); });
    }

    // Whether the newest icon still answers.
    bool isIconThere()
    {
        QDBusMessage call = QDBusMessage::createMethodCall(items().last(), "/StatusNotifierItem", "org.freedesktop.DBus.Properties", "Get");
        call << "org.kde.StatusNotifierItem" << "Status";
        const QDBusPendingCallWatcher answer(QDBusConnection::sessionBus().asyncCall(call));
        REQUIRE(eventually([&] { return answer.isFinished(); }));
        return !answer.isError();
    }
    QVariant property(const QString& name)
    {
        return ask(items().last(), "/StatusNotifierItem", "org.freedesktop.DBus.Properties", "Get", {"org.kde.StatusNotifierItem", name})
            .value(0).value<QDBusVariant>().variant();
    }
    void click(const QString& method) { ask(items().last(), "/StatusNotifierItem", "org.kde.StatusNotifierItem", method, {0, 0}); }
    QString toolTip()
    {
        const auto argument = property("ToolTip").value<QDBusArgument>();
        QString icon, title, more;
        argument.beginStructure();
        argument >> icon;
        pictures(argument);
        argument >> title >> more;
        argument.endStructure();
        return title;
    }
    QImage picture(int size)
    {
        for (const QImage& image : pictures(property("IconPixmap").value<QDBusArgument>())) {
            if (image.width() == size)
                return image;
        }
        return {};
    }
    QList<Item> menu()
    {
        const QList<QVariant> answer = ask(items().last(), menuPath(), "com.canonical.dbusmenu", "GetLayout", {0, -1, QStringList()});
        return itemsOf(answer.value(1).value<QDBusArgument>());
    }
    Item entry(const QString& text)
    {
        for (const Item& item : menu()) {
            if (item.text == text)
                return item;
        }
        return {};
    }
    void choose(const QString& text)
    {
        INFO(text.toStdString());
        const Item item = entry(text);
        REQUIRE(item.id != 0);
        ask(items().last(), menuPath(), "com.canonical.dbusmenu", "Event",
            {item.id, "clicked", QVariant::fromValue(QDBusVariant(QString())), QVariant::fromValue(0u)});
    }

private:
    static QString name()
    {
        static int number = 0;
        return "played-tray-" + QString::number(++number);
    }
    QString menuPath() { return property("Menu").value<QDBusObjectPath>().path(); }
    static QList<QImage> pictures(const QDBusArgument& argument)
    {
        QList<QImage> images;
        argument.beginArray();
        while (!argument.atEnd()) {
            int width = 0, height = 0;
            QByteArray data;
            argument.beginStructure();
            argument >> width >> height >> data;
            argument.endStructure();
            REQUIRE(data.size() == width * height * 4);
            QImage image(width, height, QImage::Format_ARGB32);
            for (int i = 0; i < width * height; ++i)
                image.setPixel(i % width, i / width, qFromBigEndian<quint32>(data.constData() + i * 4));
            images << image;
        }
        argument.endArray();
        return images;
    }

    QThread m_thread;
    Watcher m_watcher;
    QDBusConnection m_bus;
};

std::optional<TrayLook> lookOf(const QImage& image)
{
    for (const TrayLook look : {TrayLook::Recording, TrayLook::Paused, TrayLook::Trouble}) {
        if (trayIcon(look).pixmap(QSize(22, 22), 1.0).toImage().convertToFormat(QImage::Format_ARGB32) == image)
            return look;
    }
    return {};
}

// Clip with its real recorder.
class RunningClip {
    const QTemporaryDir m_runtime; // go last
    const HistoryFile m_file;

public:
    explicit RunningClip(const QString& platform = {})
    {
        qputenv("XDG_RUNTIME_DIR", m_runtime.path().toUtf8());
        Recording::Settings settings;
        settings.recorder = QStringLiteral(CLIP_RECORDER);
        settings.platform = platform;
        settings.adoptMs = 0;
        prepare(m_file, [](HistoryStore& store) { REQUIRE(store.add(textCopy("a"))); });
        program = std::make_unique<ClipApp>(m_file.path(), Language::Russian, settings);
        finished = std::make_unique<QSignalSpy>(program.get(), &ClipApp::finished);
        REQUIRE(program->start() == ClipApp::Start::Running);
        REQUIRE(eventually([&] { return window().isUpToDate() && window().isActiveWindow(); }, 10'000));
    }
    MainWindow& window() const { return program->window(); }
    Recording& recording() const { return program->recording(); }

    std::unique_ptr<ClipApp> program;
    std::unique_ptr<QSignalSpy> finished;
};

} // namespace

TEST_CASE("Tray icon shows the state")
{
    PlayedTray desktop;
    RecordingWindow test;
    test.open();
    test.connectRecorder();
    const Tray tray(*test.recording, Wording(Language::Russian));
    REQUIRE(desktop.hasIcon());
    const auto shows = [&](TrayLook look, const QString& words) {
        INFO(words.toStdString());
        const bool isSeen = eventually([&] { return lookOf(desktop.picture(22)) == look; }, 1'000);
        CHECK(isSeen);
        CHECK(desktop.toolTip() == "Clip · " + words);
        const Item first = desktop.menu().value(0);
        CHECK(first.text == words);
        CHECK_FALSE(first.isEnabled);
    };
    shows(TrayLook::Recording, "Запись включена");
    test.recording->setPaused(true);
    shows(TrayLook::Paused, "Запись приостановлена");
    test.recording->setPaused(false);
    shows(TrayLook::Recording, "Запись включена");
    test.service->failNext(StoreError::DiskFull, 100);
    test.copy("text");
    REQUIRE(eventually([&] { return test.recording->trouble().has_value(); }));
    shows(TrayLook::Trouble, "Запись не работает: на диске нет места");
    test.service->failNext(StoreError::DiskFull, 0);
    REQUIRE(eventually([&] { return !test.recording->trouble().has_value(); }));
    shows(TrayLook::Recording, "Запись включена");

    test.recorder->send(Problem{ProblemKind::TooLarge, 1});
    test.recorder->send(Problem{ProblemKind::NoAnswer, 1});
    REQUIRE(eventually([&] { return test.recording->report().noAnswer == 1; }));
    shows(TrayLook::Trouble, "Не записано копий: 2");
    test.recording->setPaused(true);
    shows(TrayLook::Paused, "Запись приостановлена");
    test.recording->setPaused(false);
    test.recording->dismissReport();
    shows(TrayLook::Recording, "Запись включена");
    test.recorder->send(Problem{ProblemKind::FormattingLeftOut, 1});
    test.recorder->send(Problem{ProblemKind::Loop, 1});
    REQUIRE(eventually([&] { return test.recording->report().loop; }));
    shows(TrayLook::Trouble, "Одна из программ меняла буфер обмена слишком часто, записано только последнее");
    test.recording->dismissLoop();
    shows(TrayLook::Recording, "Запись включена"); // formatting that was left out is no trouble
}

TEST_CASE("Tray and window name the end of the pause")
{
    PlayedTray desktop;
    RecordingWindow test;
    test.open();
    test.connectRecorder();
    const Tray tray(*test.recording, Wording(Language::Russian));
    REQUIRE(desktop.hasIcon());
    test.recording->pauseFor(std::chrono::hours(1));
    const QString words = "Запись приостановлена до " + Wording(Language::Russian).time(*test.recording->pausedUntil());
    CHECK(eventually([&] { return desktop.toolTip() == "Clip · " + words; }));
    CHECK(desktop.menu().value(0).text == words);
    CHECK(test.says(words));
    CHECK(test.buttonName() == u"Возобновить запись");
    test.recording->pauseFor({});
    CHECK(eventually([&] { return desktop.toolTip() == u"Clip · Запись приостановлена"; }));
    CHECK(test.says("Запись приостановлена"));
}

TEST_CASE("Another Qt is told")
{
    PlayedTray desktop;
    RecordingWindow test;
    test.open();
    test.connectRecorder();
    const Tray tray(*test.recording, Wording(Language::Russian));
    REQUIRE(desktop.hasIcon());
    REQUIRE(eventually([&] { return desktop.toolTip() == "Clip · Запись включена"; }));
    const auto count = desktop.menu().size();
    CHECK_FALSE(test.child("otherQt")->isVisible());
    test.recorder->send(State{RecorderState::Recording, "other-qt"});
    REQUIRE(eventually([&] { return test.child("otherQt")->isVisible(); }));
    CHECK(test.label("otherQt")
          == u"Система обновила библиотеку Qt, и этот пакет Clip к ней не подходит. Запись работает, но названия программ и вставка "
             "в программы не действуют. Установите новый пакет Clip.");
    CHECK(eventually([&] { return desktop.toolTip() == "Clip · Запись включена\nНужен новый пакет Clip"; }));
    const auto menu = desktop.menu();
    CHECK(menu.size() == count + 1);
    CHECK(menu.value(0).text == u"Запись включена");
    CHECK(menu.value(1).text == u"Нужен новый пакет Clip");
    CHECK_FALSE(menu.value(1).isEnabled);
    CHECK(lookOf(desktop.picture(22)) == TrayLook::Recording);
    test.copy("copied");
    CHECK(eventually([&] { return test.titles().value(0) == u"copied"; }));
}

TEST_CASE("Message about Qt is dismissed")
{
    PlayedTray desktop;
    RecordingWindow test;
    test.open();
    test.connectRecorder();
    const Tray tray(*test.recording, Wording(Language::Russian));
    REQUIRE(desktop.hasIcon());
    test.recorder->send(State{RecorderState::Recording, "other-qt"});
    REQUIRE(eventually([&] { return test.child("otherQt")->isVisible(); }));
    test.click("otherQtDismiss");
    CHECK_FALSE(test.child("otherQt")->isVisible());
    test.recorder.reset(); // as after a crash
    test.received.clear();
    test.connectRecorder();
    test.recorder->send(State{RecorderState::Recording, "other-qt"});
    QTest::qWait(300);
    CHECK_FALSE(test.child("otherQt")->isVisible());
    CHECK(desktop.menu().value(1).text == u"Нужен новый пакет Clip");
}

TEST_CASE("Tray names the trouble with the extension")
{
    PlayedTray desktop;
    PlayedGnome gnome;
    gnome.set(PlayedGnome::Inactive, true);
    RecordingWindow test;
    test.settings.extension = {.holdMs = 50, .silenceMs = 60'000, .askMs = 50};
    test.open();
    test.connectRecorder();
    const Tray tray(*test.recording, Wording(Language::Russian));
    REQUIRE(desktop.hasIcon());
    test.recorder->send(State{RecorderState::NotWorking, "waiting-for-extension"});
    CHECK(eventually([&] { return desktop.menu().value(0).text == u"Запись запускается"; }));
    CHECK(lookOf(desktop.picture(22)) == TrayLook::Recording);
    gnome.set(PlayedGnome::Inactive, false);
    CHECK(eventually([&] { return desktop.menu().value(0).text == u"Запись не работает: расширение выключено"; }));
    CHECK(lookOf(desktop.picture(22)) == TrayLook::Trouble);
}

TEST_CASE("Shapes of the tray icon")
{
    for (const int size : {22, 64}) {
        for (const QColor& panel : {QColor(0xef, 0xf0, 0xf1), QColor(0x2a, 0x2e, 0x32)}) {
            QList<QImage> looks;
            for (const TrayLook look : {TrayLook::Recording, TrayLook::Paused, TrayLook::Trouble}) {
                QImage image(size, size, QImage::Format_RGB32);
                image.fill(panel);
                QPainter painter(&image);
                painter.drawPixmap(0, 0, trayIcon(look).pixmap(QSize(size, size), 1.0));
                painter.end();
                looks << image.convertToFormat(QImage::Format_Grayscale8);
            }
            QImage empty(size, size, QImage::Format_RGB32);
            empty.fill(panel);
            looks << empty.convertToFormat(QImage::Format_Grayscale8);
            for (qsizetype one = 0; one < looks.size(); ++one) {
                for (qsizetype other = 0; other < one; ++other) {
                    INFO(size << " pixels, " << panel.name().toStdString() << ", " << one << " and " << other);
                    int differing = 0;
                    for (int y = 0; y < size; ++y) {
                        for (int x = 0; x < size; ++x)
                            differing += std::abs(qGray(looks[one].pixel(x, y)) - qGray(looks[other].pixel(x, y))) > 40 ? 1 : 0;
                    }
                    CHECK(differing > size * size / 10);
                }
            }
        }
    }
}

TEST_CASE("Clicks on the tray icon")
{
    PlayedTray desktop;
    const RunningClip clip;
    REQUIRE(desktop.hasIcon());
    MainWindow& window = clip.window();
    window.close();
    QTest::qWait(100);
    REQUIRE_FALSE(window.isVisible());
    desktop.click("Activate");
    CHECK(eventually([&] { return window.isVisible() && window.isActiveWindow(); }));

    window.showMinimized();
    REQUIRE(eventually([&] { return window.isMinimized(); }));
    desktop.click("SecondaryActivate");
    CHECK(eventually([&] { return !window.isMinimized() && window.isActiveWindow(); }));

    auto* search = window.findChild<QLineEdit*>("search");
    search->setText("a");
    QWidget above;
    above.setGeometry(window.geometry());
    above.show();
    REQUIRE(QTest::qWaitForWindowActive(&above));
    desktop.click("Activate");
    CHECK(eventually([&] { return window.isActiveWindow(); }));
    desktop.click("Activate"); // also when it is in front already
    QTest::qWait(100);
    CHECK(window.isVisible());
    CHECK(search->text() == u"a");
}

TEST_CASE("Menu of the tray icon")
{
    PlayedTray desktop;
    const RunningClip clip;
    MainWindow& window = clip.window();
    REQUIRE(desktop.hasIcon());
    REQUIRE(eventually([&] { return clip.recording().recorderPid() > 0; }, 10'000));
    const auto recorder = static_cast<pid_t>(clip.recording().recorderPid());
    const auto texts = [&] {
        QStringList all;
        for (const Item& item : desktop.menu())
            all << (item.isSeparator ? "-" : item.text);
        return all;
    };
    CHECK(texts() == QStringList{"Запись включена", "Открыть Clip", "Приостановить запись", "-", "Настройки…", "Завершить Clip"});
    window.close();
    desktop.choose("Открыть Clip");
    CHECK(eventually([&] { return window.isVisible() && window.isActiveWindow(); }));

    const auto* button = window.findChild<QPushButton*>("pauseRecording");
    desktop.choose("Приостановить запись");
    CHECK(eventually([&] { return clip.recording().isPaused() && button->accessibleName() == u"Возобновить запись"; }));
    CHECK(eventually([&] { return texts() == QStringList{"Запись приостановлена", "Открыть Clip", "Возобновить запись", "-", "Настройки…", "Завершить Clip"}; }));
    desktop.choose("Возобновить запись");
    CHECK(eventually([&] { return !clip.recording().isPaused() && button->accessibleName() == u"Приостановить запись"; }));

    desktop.choose("Настройки…");
    CHECK(eventually([&] { return clip.program->settingsWindow() && clip.program->settingsWindow()->isActiveWindow(); }));

    const QString item = desktop.items().last();
    desktop.choose("Завершить Clip");
    CHECK(eventually([&] { return clip.finished->size() == 1; }));
    CHECK_FALSE(window.isVisible());
    CHECK(eventually([&] { return ::kill(recorder, 0) != 0; }));
    // The icon goes at once, not only with the program.
    CHECK(eventually([&] { return !QDBusConnection::sessionBus().interface()->isServiceRegistered(item).value(); }));
}

TEST_CASE("Pausing where recording is not supported")
{
    PlayedTray desktop;
    const RunningClip clip("offscreen");
    REQUIRE(desktop.hasIcon());
    REQUIRE(eventually([&] { return clip.recording().state() == Recording::State::Unsupported; }, 10'000));
    CHECK(eventually([&] { return !desktop.entry("Приостановить запись").isEnabled; }));
    CHECK(desktop.menu().value(0).text == u"Запись на этом рабочем столе не поддерживается");
    clip.window().close();
    desktop.choose("Открыть Clip");
    CHECK(eventually([&] { return clip.window().isVisible(); }));
    desktop.choose("Завершить Clip");
    CHECK(eventually([&] { return clip.finished->size() == 1; }));
}

TEST_CASE("Tray appears later and comes back")
{
    const RunningClip clip;
    QTest::qWait(200);
    clip.window().close();
    std::optional<PlayedTray> desktop(std::in_place, false);
    QTest::qWait(300);
    CHECK(desktop->items().isEmpty()); // the service is there, but nothing that shows icons
    for (int round = 0; round < 2; ++round) {
        INFO("round " << round);
        if (round == 0)
            desktop->hostAppears();
        else
            desktop.emplace();
        REQUIRE(desktop->hasIcon());
        QTest::qWait(300);
        CHECK(desktop->items().size() == 1);
        desktop->click("Activate");
        CHECK(eventually([&] { return clip.window().isVisible(); }));
        clip.window().close();
        desktop.reset();
        QTest::qWait(100);
    }
}

TEST_CASE("Tray icon is switched off and on")
{
    std::optional<PlayedTray> desktop(std::in_place);
    RecordingWindow test;
    test.open();
    test.connectRecorder();
    Tray tray(*test.recording, Wording(Language::Russian));
    const QSignalSpy opened(&tray, &Tray::openWanted);
    REQUIRE(desktop->hasIcon());
    CHECK(desktop->menu().size() > 3); // the panel has it open

    tray.setWanted(false);
    CHECK(eventually([&] { return !desktop->isIconThere(); }, 1'000));
    desktop->hostAppears();
    QTest::qWait(300);
    CHECK(desktop->items().size() == 1);
    desktop.reset();
    desktop.emplace(); // the panel starts anew
    test.recording->setPaused(true);
    QTest::qWait(300);
    CHECK(desktop->items().isEmpty());

    tray.setWanted(true);
    REQUIRE(desktop->hasIcon());
    QTest::qWait(300);
    CHECK(desktop->items().size() == 1);
    CHECK(lookOf(desktop->picture(22)) == TrayLook::Paused);
    CHECK(desktop->toolTip() == u"Clip · Запись приостановлена");
    desktop->click("Activate");
    CHECK(opened.size() == 1);
    desktop->choose("Возобновить запись");
    CHECK(eventually([&] { return !test.recording->isPaused(); }));

    // Quickly, while the answers of the desktop are on their way.
    tray.setWanted(false);
    REQUIRE(eventually([&] { return !desktop->isIconThere(); }, 1'000));
    for (const bool on : {true, false, true, false, true})
        tray.setWanted(on);
    REQUIRE(eventually([&] { return desktop->items().size() == 2; }));
    QTest::qWait(300);
    CHECK(desktop->items().size() == 2);
    CHECK(desktop->isIconThere());
    for (const bool on : {false, true, false})
        tray.setWanted(on);
    QTest::qWait(300);
    CHECK_FALSE(desktop->isIconThere());

    const Tray unwanted(*test.recording, Wording(Language::Russian), false);
    QTest::qWait(300);
    CHECK_FALSE(desktop->isIconThere());
}

TEST_CASE("Tray icon follows the settings of the program")
{
    PlayedTray desktop;
    const RunningClip clip;
    REQUIRE(desktop.hasIcon());
    Settings& settings = clip.program->retention().settings();
    settings.setGeneral({.hasTray = false});
    CHECK(eventually([&] { return !desktop.isIconThere(); }, 1'000));
    CHECK(clip.window().isVisible());

    settings.setGeneral({});
    CHECK(eventually([&] { return desktop.isIconThere(); }));
}

TEST_CASE("Desktop without a tray")
{
    const RunningClip clip;
    MainWindow& window = clip.window();
    window.close();
    QTest::qWait(300);
    OtherProgram second(CLIP_PROGRAM, {});
    CHECK(second.wait() == 0);
    CHECK(second.errors() == "");
    CHECK(eventually([&] { return window.isVisible() && window.isActiveWindow(); }));
    for (const QLabel* label : window.findChildren<QLabel*>()) {
        if (label->isVisible())
            CHECK_FALSE(label->text().contains("трей", Qt::CaseInsensitive));
    }
    REQUIRE(eventually([&] { return clip.recording().recorderPid() > 0; }, 10'000));
    QTest::mouseClick(window.findChild<QPushButton*>("pauseRecording"), Qt::LeftButton);
    CHECK(clip.recording().isPaused());
    emit window.quitWanted();
    CHECK(eventually([&] { return clip.finished->size() == 1; }));
}

TEST_CASE("Quitting while the tray is asked")
{
    PlayedTray desktop;
    RecordingWindow test;
    test.open();
    {
        const Tray gone(*test.recording, Wording(Language::Russian)); // destroyed before the answer
    }
    Tray tray(*test.recording, Wording(Language::Russian));
    tray.hide();
    QTest::qWait(300);
    CHECK(desktop.items().isEmpty());
}

#include "tray_test.moc"
