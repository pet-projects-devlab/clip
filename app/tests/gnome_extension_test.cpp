#include "gnome_extension.hpp"

#include "notification.hpp"
#include "played_gnome.hpp"
#include "program.hpp"
#include "recording_text.hpp"
#include "recording_window_fixture.hpp"

#include <QDir>
#include <QTemporaryDir>

using namespace clip;
using namespace clip::app;
using namespace clip::handover;
using namespace clip::test;

namespace {

using Trouble = GnomeExtension::Trouble;

const State waiting{RecorderState::NotWorking, QStringLiteral("waiting-for-extension")};
const State otherVersion{RecorderState::NotWorking, QStringLiteral("extension-version")};
const State recordingAgain{RecorderState::Recording, {}};

// The window on GNOME; the test plays the recorder, GNOME Shell and the desktop's notifications.
class GnomeTest : public RecordingWindow {
public:
    GnomeTest()
    {
        qputenv("XDG_CURRENT_DESKTOP", "ubuntu:GNOME");
        qputenv("WAYLAND_DISPLAY", "wayland-0");
        settings.extension = {.holdMs = 100, .silenceMs = 400, .askMs = 50};
        gnome.set(PlayedGnome::Active, true);
    }
    ~GnomeTest()
    {
        qunsetenv("XDG_CURRENT_DESKTOP");
        qunsetenv("WAYLAND_DISPLAY");
    }
    void start()
    {
        open();
        connectRecorder();
        watch();
    }
    // As a new start of Clip does it.
    void watch()
    {
        notification.reset();
        notification = std::make_unique<TroubleNotification>(*recording, *window, Wording(language), QDBusConnection::sessionBus(), 300);
    }
    void send(const State& state) { recorder->send(state); }
    bool isNoticeShown() const { return child("extension")->isVisible(); }

    PlayedGnome gnome;
    PlayedNotifications notifications;
    std::unique_ptr<TroubleNotification> notification; // goes before the window
};

// A copy of the extension in a data folder.
class ExtensionFiles {
public:
    explicit ExtensionFiles(const QString& dataFolder, const QByteArray& metadata = {})
        : m_folder(dataFolder + "/gnome-shell/extensions/clip@devlab.by")
    {
        REQUIRE(QDir().mkpath(m_folder));
        write(metadata);
    }
    ~ExtensionFiles() { QDir(m_folder).removeRecursively(); }
    void write(const QByteArray& metadata) const
    {
        QFile file(m_folder + "/metadata.json");
        REQUIRE(file.open(QIODevice::WriteOnly));
        REQUIRE(file.write(metadata) == metadata.size());
    }
    QByteArray metadata() const
    {
        QFile file(m_folder + "/metadata.json");
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }
    const QString& folder() const { return m_folder; }

private:
    const QString m_folder;
};

const QByteArray without52 = R"({"shell-version": ["48", "50", "51"]})";
const QByteArray with52 = R"({"shell-version": ["51", "52"]})";

// Data folders of the user and of the system, empty at first.
class DataFolders {
public:
    DataFolders()
    {
        REQUIRE(QDir().mkpath(user()));
        REQUIRE(QDir().mkpath(system()));
        useUser(user());
        qputenv("XDG_DATA_DIRS", (system() + ":/usr/local/share:/usr/share").toUtf8());
    }
    ~DataFolders()
    {
        qputenv("XDG_DATA_HOME", m_userBefore);
        qputenv("HOME", m_homeBefore);
        if (m_systemBefore.isNull())
            qunsetenv("XDG_DATA_DIRS");
        else
            qputenv("XDG_DATA_DIRS", m_systemBefore);
    }
    QString root() const { return m_root.path(); }
    QString user() const { return root() + "/user"; }
    QString system() const { return root() + "/system"; }
    void useUser(const QString& folder) const { qputenv("XDG_DATA_HOME", folder.toUtf8()); }
    void useHome(const QString& folder) const { qputenv("HOME", folder.toUtf8()); }

private:
    const QTemporaryDir m_root;
    const QByteArray m_userBefore = qgetenv("XDG_DATA_HOME");
    const QByteArray m_homeBefore = qgetenv("HOME");
    const QByteArray m_systemBefore = qgetenv("XDG_DATA_DIRS");
};

constexpr int severalPolls = 700; // longer than silence and hold together

} // namespace

TEST_CASE("Each reason is named with its remedy")
{
    const DataFolders folders;
    GnomeTest test;
    test.start();
    const auto isNamed = [&](const char* name, const State& state, const QString& reason, const QString& remedy, bool hasButton = false) {
        INFO(name);
        test.send(state);
        CHECK(test.says("Запись не работает: " + reason));
        CHECK(test.isNoticeShown());
        INFO(test.label("extension").toStdString());
        CHECK(test.label("extension").contains(remedy));
        CHECK(test.child("extensionButton")->isVisible() == hasButton);
        test.send(recordingAgain);
        CHECK(test.says("Запись включена"));
        CHECK_FALSE(test.isNoticeShown());
    };

    test.gnome.info = {};
    isNamed("missing", waiting, "нет расширения", "Установите Clip заново");
    {
        const ExtensionFiles files(folders.system());
        isNamed("new to GNOME", waiting, "нужен новый вход", "Выйдите из системы и войдите снова");
    }
    test.gnome.set(PlayedGnome::OutOfDate, true);
    test.gnome.version = "52.1";
    isNamed("version", waiting, "GNOME 52 не поддерживается", "История сохранена. Запись, горячие клавиши и вставка заработают после обновления Clip.");
    test.gnome.set(PlayedGnome::Inactive, true);
    test.gnome.areAllOn = false;
    isNamed("all off", waiting, "все расширения выключены", "Включите их в программе «Расширения»");
    test.gnome.areAllOn = true;
    test.gnome.set(PlayedGnome::Inactive, false);
    isNamed("off", waiting, "расширение выключено", "Сейчас оно выключено", true);
    test.gnome.set(PlayedGnome::Error, true, "TypeError: <b>x</b> is\nnull" + QString(500, u'z'));
    isNamed("error", waiting, "ошибка расширения", "войдите снова. TypeError: <b>x</b> is null" + QString(170, u'z'));
    test.gnome.set(PlayedGnome::Active, true);
    isNamed("older one still running", otherVersion, "нужен новый вход", "Clip обновлён. Выйдите из системы и войдите снова");
    {
        const ExtensionFiles own(folders.user()), installed(folders.system());
        isNamed("own copy", otherVersion, "лишняя копия расширения", "Удалите эту папку, выйдите из системы и войдите снова");
    }
    CHECK(test.gnome.turnedOn.isEmpty()); // nothing without being asked
}

TEST_CASE("Supporting Clip installed but no new login yet")
{
    const DataFolders folders;
    const ExtensionFiles installed(folders.system(), without52);
    GnomeTest test;
    test.gnome.set(PlayedGnome::OutOfDate, true);
    test.gnome.version = "52.1";
    SECTION("a finished GNOME") {}
    SECTION("a beta of GNOME") { test.gnome.version = "52.beta"; }
    SECTION("the user's data folder is a link to the system's") // so there is nothing to delete
    {
        const QString link = folders.root() + "/link";
        REQUIRE(QFile::link(folders.system(), link));
        folders.useUser(link);
    }
    test.start();
    test.send(waiting);
    REQUIRE(test.says("Запись не работает: GNOME 52 не поддерживается"));
    for (const char* unreadable : {"", "{", "[]", "{}", R"({"shell-version": "52"})", R"({"shell-version": [52, null]})"}) {
        INFO(unreadable);
        installed.write(unreadable);
        QTest::qWait(200);
        CHECK(test.label("recordingState") == u"Запись не работает: GNOME 52 не поддерживается");
    }
    installed.write(with52);
    CHECK(test.says("Запись не работает: нужен новый вход"));
    CHECK(test.label("extension") == u"Clip обновлён. Выйдите из системы и войдите снова, чтобы запись продолжилась.");
}

TEST_CASE("Own copy causes trouble")
{
    const DataFolders folders;
    const ExtensionFiles own(folders.user(), without52), installed(folders.system(), with52);
    QString shown = own.folder();
    State state = waiting;
    GnomeTest test;
    SECTION("its list lacks this GNOME")
    {
        test.gnome.set(PlayedGnome::OutOfDate, true);
        test.gnome.version = "52.1";
    }
    SECTION("it has an error") { test.gnome.set(PlayedGnome::Error, true, "TypeError"); }
    SECTION("it is active, but it does not come") {}
    SECTION("it cannot record with this Clip, and the data folder is reached through a link in the home folder")
    {
        REQUIRE(QFile::link(folders.user(), folders.root() + "/link"));
        folders.useUser(folders.root() + "/link");
        folders.useHome(folders.root());
        shown = "~/link/gnome-shell/extensions/clip@devlab.by";
        state = otherVersion;
    }
    test.start();
    test.send(state);
    REQUIRE(test.says("Запись не работает: лишняя копия расширения"));
    CHECK(test.label("extension") == "GNOME использует отдельную копию расширения Clip из папки " + shown
              + ", а не установленную вместе с Clip. Удалите эту папку, выйдите из системы и войдите снова.");
    QStringList seen;
    QObject::connect(test.recording.get(), &Recording::changed, test.window.get(), [&] { seen << test.label("recordingState"); });
    QTest::qWait(severalPolls);
    CHECK(seen.isEmpty()); // the message stays
    CHECK(own.metadata() == without52);
}

TEST_CASE("Own copy that works")
{
    const DataFolders folders;
    const ExtensionFiles own(folders.user(), without52), installed(folders.system(), with52);
    GnomeTest test;
    test.start();
    test.send(recordingAgain);
    QTest::qWait(severalPolls);
    CHECK(test.says("Запись включена"));
    CHECK_FALSE(test.isNoticeShown());
    CHECK(test.notifications.told.isEmpty());
    // The recorder's own trouble does not come from the copy.
    test.send(State{RecorderState::NotWorking, QStringLiteral("no-connection")});
    CHECK(test.says("Запись не работает: ошибка расширения"));
}

TEST_CASE("Neither copy names this GNOME")
{
    const DataFolders folders;
    const ExtensionFiles own(folders.user(), without52);
    std::optional<ExtensionFiles> installed;
    GnomeTest test;
    test.gnome.set(PlayedGnome::OutOfDate, true);
    test.gnome.version = "52.1";
    SECTION("both") { installed.emplace(folders.system(), without52); }
    SECTION("only the user's, which names it by now") { own.write(with52); }
    test.start();
    test.send(waiting);
    REQUIRE(test.says("Запись не работает: GNOME 52 не поддерживается"));
    CHECK_FALSE(test.label("extension").contains("Удалите"));
}

TEST_CASE("Odd answers of GNOME Shell")
{
    GnomeTest test;
    test.settings.extension.silenceMs = 1'500; // so that the first text is seen also on a busy computer
    SECTION("no answer") { test.gnome.isSilent = true; }
    SECTION("active, but it does not come") {}
    SECTION("no fields") { test.gnome.info = {{"uuid", "clip@devlab.by"}}; }
    SECTION("fields of other types") { test.gnome.info = {{"state", "x"}, {"enabled", QStringList("y")}}; }
    SECTION("an unknown state") { test.gnome.info = {{"state", 99.0}, {"enabled", true}}; }
    test.start();
    test.send(waiting);
    CHECK(test.says("Запись запускается"));
    CHECK(test.says("Запись не работает: ошибка расширения"));
    CHECK(test.label("extension") == u"Расширение Clip остановилось из-за ошибки. Выйдите из системы и войдите снова.");
    test.gnome.isSilent = false;
    test.send(recordingAgain);
    CHECK(test.says("Запись включена"));
}

TEST_CASE("News of GNOME Shell are noticed at once")
{
    GnomeTest test;
    test.settings.extension = {.holdMs = 50, .silenceMs = 60'000, .askMs = 60'000};
    test.start();
    test.send(waiting);
    REQUIRE(test.says("Запись запускается"));
    QTest::qWait(300);
    CHECK(test.child("recordingState")->width() >= test.child("recordingState")->sizeHint().width()); // all of it can be read
    test.gnome.set(PlayedGnome::Inactive, false);
    test.gnome.tellState();
    CHECK(test.says("Запись не работает: расширение выключено"));
    test.gnome.areAllOn = false;
    test.gnome.tellProperty();
    CHECK(test.says("Запись не работает: все расширения выключены"));
    test.gnome.areAllOn = true;
    test.gnome.tellProperty();
    REQUIRE(test.says("Запись не работает: расширение выключено"));
    // With the keyboard: from the search field to the button.
    test.search()->setFocus();
    for (int i = 0; i < 30 && QApplication::focusWidget() != test.child("extensionButton"); ++i)
        test.press(Qt::Key_Tab);
    REQUIRE(QApplication::focusWidget() == test.child("extensionButton"));
    test.press(Qt::Key_Space);
    CHECK(eventually([&] { return test.gnome.turnedOn == QStringList{"clip@devlab.by"}; }));
    CHECK(test.says("Запись запускается"));
    CHECK_FALSE(test.isNoticeShown());
}

TEST_CASE("Locked screen is not trouble")
{
    GnomeTest test;
    test.start();
    QStringList shown;
    QObject::connect(test.recording.get(), &Recording::changed, test.window.get(), [&] { shown << test.label("recordingState"); });
    for (const PlayedGnome::State state : {PlayedGnome::Deactivating, PlayedGnome::Inactive, PlayedGnome::Activating, PlayedGnome::Initialised}) {
        test.gnome.set(state, true);
        test.send(waiting);
        QTest::qWait(1'000); // more than twice as long as silence and hold together
    }
    CHECK(test.label("recordingState") == u"Запись запускается");
    test.gnome.set(PlayedGnome::Active, true);
    test.send(recordingAgain);
    CHECK(test.says("Запись включена"));
    for (const QString& state : std::as_const(shown))
        CHECK_FALSE(state.contains("не работает"));
    CHECK(test.notifications.told.isEmpty());
}

TEST_CASE("Older extension is noticed only while everything else works")
{
    GnomeTest test;
    test.settings.olderMs = 500;
    test.start();
    const auto isTold = [&] { return test.child("extensionOlder")->isVisible(); };
    QTest::qWait(700);
    CHECK_FALSE(isTold()); // not on GNOME
    CHECK_FALSE(test.recording->isExtensionOlder());

    SECTION("the extension connects in time, and later never again")
    {
        test.recording->setDesktopConnected(false);
        QTest::qWait(300);
        test.recording->setDesktopConnected(true);
        QTest::qWait(700);
        CHECK_FALSE(isTold());
        test.recording->setDesktopConnected(false);
        QTest::qWait(300);
        CHECK_FALSE(isTold());
        CHECK(eventually([&] { return isTold(); }, 1'000));
        CHECK(test.recording->isExtensionOlder());
        CHECK(test.label("recordingState") == u"Запись включена");
        test.recording->setPaused(true);
        CHECK(isTold());
        test.recording->setDesktopConnected(true); // after the next login, or it only took long
        CHECK_FALSE(isTold());
        CHECK_FALSE(test.recording->isExtensionOlder());
    }
    SECTION("the screen is locked")
    {
        test.recording->setDesktopConnected(false);
        QTest::qWait(300);
        test.gnome.set(PlayedGnome::Inactive, true);
        test.send(waiting);
        QTest::qWait(1'000);
        CHECK_FALSE(isTold());
        test.gnome.set(PlayedGnome::Active, true);
        test.send(recordingAgain);
        QTest::qWait(300);
        CHECK_FALSE(isTold()); // the time begins anew
        test.recording->setDesktopConnected(true);
        QTest::qWait(700);
        CHECK_FALSE(isTold());
    }
    SECTION("it is told once")
    {
        test.recording->setDesktopConnected(false);
        REQUIRE(eventually([&] { return isTold(); }, 1'500));
        QTest::mouseClick(test.child("extensionOlderDismiss"), Qt::LeftButton);
        CHECK_FALSE(isTold());
        test.recording->setPaused(true);
        test.recording->setPaused(false);
        CHECK_FALSE(isTold());
        CHECK(test.recording->isExtensionOlder());
    }
}

TEST_CASE("No notification when it is not wanted")
{
    GnomeTest test;
    test.gnome.set(PlayedGnome::Inactive, false);
    test.start();
    SECTION("paused")
    {
        test.window->close();
        test.recording->setPaused(true);
        test.send(waiting);
        QTest::qWait(1'000);
        CHECK(test.notifications.told.isEmpty());
        test.recording->setPaused(false);
        CHECK(eventually([&] { return test.notifications.told.size() == 1; }));
    }
    SECTION("the open window has shown the reason")
    {
        test.send(waiting);
        REQUIRE(eventually([&] { return test.isNoticeShown(); }));
        test.window->close();
        QTest::qWait(700);
        test.watch();
        QTest::qWait(700);
        CHECK(test.notifications.told.isEmpty());
    }
    SECTION("the window is opened when the reason is there already")
    {
        test.window->close();
        test.send(waiting);
        REQUIRE(eventually([&] { return test.recording->extensionTrouble().has_value(); }));
        test.window->showFresh();
        test.window->close();
        QTest::qWait(700);
        CHECK(test.notifications.told.isEmpty());
    }
    SECTION("the reason goes in time")
    {
        test.window->close();
        test.send(waiting);
        REQUIRE(eventually([&] { return test.recording->extensionTrouble().has_value(); }));
        test.send(recordingAgain);
        QTest::qWait(700);
        CHECK(test.notifications.told.isEmpty());
    }
}

TEST_CASE("Notification names the reason and opens the window")
{
    GnomeTest test;
    test.gnome.set(PlayedGnome::Error, true, "<b>x</b> & y");
    test.start();
    test.window->close();
    test.send(waiting);
    REQUIRE(eventually([&] { return test.notifications.told.size() == 1; }));
    const PlayedNotifications::Told told = test.notifications.told.first();
    CHECK(told.title == u"Clip не записывает скопированное");
    CHECK(told.text.endsWith("войдите снова. &lt;b&gt;x&lt;/b&gt; &amp; y")); // GNOME reads it as formatted text
    CHECK(told.actions.value(0) == u"default");
    CHECK(told.hints.value("desktop-entry").toString() == u"org.clip.Clip");
    const QSignalSpy opened(test.notification.get(), &TroubleNotification::openWanted);
    test.notifications.choose("token-1");
    REQUIRE(eventually([&] { return !opened.isEmpty(); }));
    CHECK(opened.first().value(0).toString() == u"token-1");
    test.watch(); // a new start in the same login
    QTest::qWait(700);
    CHECK(test.notifications.told.size() == 1);
}

TEST_CASE("Recording fails without the icon")
{
    PlayedNotifications notifications;
    RecordingWindow test;
    test.open();
    test.connectRecorder();
    test.window->close();
    std::unique_ptr<TroubleNotification> notification;
    const auto start = [&] {
        notification.reset();
        notification = std::make_unique<TroubleNotification>(*test.recording, *test.window, Wording(test.language), QDBusConnection::sessionBus(), 300);
        notification->setTold(true);
    };
    const auto setFull = [&](bool isFull) {
        test.service->failNext(StoreError::DiskFull, isFull ? 1'000 : 0);
        if (isFull)
            test.copy("text " + QString::number(QDateTime::currentMSecsSinceEpoch()));
        REQUIRE(eventually([&] { return test.recording->trouble().has_value() == isFull; }));
    };
    start();
    setFull(true);
    REQUIRE(eventually([&] { return notifications.told.size() == 1; }));
    CHECK(notifications.told.first().title == u"Clip не записывает скопированное");
    CHECK(notifications.told.first().text == u"Запись не работает: на диске нет места");
    const QSignalSpy opened(notification.get(), &TroubleNotification::openWanted);
    notifications.choose("token-1");
    REQUIRE(eventually([&] { return !opened.isEmpty(); }));
    CHECK(opened.first().value(0).toString() == u"token-1");

    setFull(false);
    setFull(true);
    QTest::qWait(700);
    start(); // a new start in the same login
    QTest::qWait(700);
    CHECK(notifications.told.size() == 1);
}

TEST_CASE("Trouble that is not told")
{
    PlayedNotifications notifications;
    RecordingWindow test;
    test.open();
    test.connectRecorder();
    TroubleNotification notification(*test.recording, *test.window, Wording(test.language), QDBusConnection::sessionBus(), 400);
    const auto setFull = [&](bool isFull) {
        test.service->failNext(StoreError::DiskFull, isFull ? 1'000 : 0);
        if (isFull)
            test.copy("text " + QString::number(QDateTime::currentMSecsSinceEpoch()));
        REQUIRE(eventually([&] { return test.recording->trouble().has_value() == isFull; }));
    };
    bool isTold = true; // by the last step, which shows that it would come
    SECTION("paused, also with a full disk")
    {
        test.window->close();
        notification.setTold(true);
        test.recording->setPaused(true);
        QTest::qWait(600);
        test.recording->setPaused(false);
        setFull(true);
        test.recording->setPaused(true);
        QTest::qWait(600);
        CHECK(notifications.told.isEmpty());
        test.recording->setPaused(false);
    }
    SECTION("for a shorter time")
    {
        test.window->close();
        notification.setTold(true);
        for (int round = 0; round < 3; ++round) {
            setFull(true);
            QTest::qWait(150);
            setFull(false);
        }
        QTest::qWait(600);
        CHECK(notifications.told.isEmpty());
        setFull(true);
    }
    SECTION("while the window is visible")
    {
        notification.setTold(true);
        setFull(true);
        QTest::qWait(600);
        test.window->close(); // it has shown it
        QTest::qWait(600);
        CHECK(notifications.told.isEmpty());
        isTold = false;
    }
    SECTION("shown by the window, and new trouble after it was closed")
    {
        notification.setTold(true);
        setFull(true);
        setFull(false);
        test.window->close();
        QTest::qWait(600);
        CHECK(notifications.told.isEmpty());
        setFull(true);
    }
    SECTION("with the icon")
    {
        test.window->close();
        setFull(true);
        QTest::qWait(600);
        notification.setTold(true);
        notification.setTold(false); // on again during the wait
        QTest::qWait(600);
        CHECK(notifications.told.isEmpty());
        notification.setTold(true); // switched off during the trouble
    }
    if (isTold)
        CHECK(eventually([&] { return notifications.told.size() == 1; }));
}

TEST_CASE("Two kinds of trouble in one login")
{
    GnomeTest test;
    test.gnome.set(PlayedGnome::Error, true, "x");
    test.start();
    test.window->close();
    test.notification->setTold(true);
    test.send(waiting);
    REQUIRE(eventually([&] { return test.notifications.told.size() == 1; }));
    QTest::qWait(500); // that of the extension alone is told by one
    CHECK(test.notifications.told.size() == 1);
    test.service->failNext(StoreError::DiskFull, 1'000);
    test.copy("text");
    REQUIRE(eventually([&] { return test.notifications.told.size() == 2; }));
    CHECK(test.notifications.told.last().text == u"Запись не работает: на диске нет места");
    const QSignalSpy opened(test.notification.get(), &TroubleNotification::openWanted);
    test.notifications.choose("token-2");
    CHECK(eventually([&] { return opened.size() == 1; }));
    test.watch();
    test.notification->setTold(true);
    QTest::qWait(700);
    CHECK(test.notifications.told.size() == 2);
}

TEST_CASE("Notices of the extension fit into the smallest window")
{
    GnomeTest test;
    test.language = GENERATE(Language::Russian, Language::English);
    test.settings.olderMs = 100;
    test.gnome.set(PlayedGnome::Error, true, QString(20, u'W') + ' ' + QString(200, u'W'));
    test.start();
    test.window->resize(test.window->minimumSize());
    const auto check = [&](const State& state) {
        test.send(state);
        REQUIRE(eventually([&] { return test.isNoticeShown(); }));
        QTest::qWait(50);
        const auto* text = test.child<Label>("extension");
        INFO(text->text().toStdString());
        CHECK(text->height() >= text->heightForWidth(text->width()));
        CHECK(test.window->size() == test.window->minimumSize());
        CHECK(test.view()->height() > 100);
        test.send(recordingAgain);
        REQUIRE(eventually([&] { return !test.isNoticeShown(); }));
    };
    check(waiting);
    check(otherVersion);
    {
        const DataFolders folders;
        const QString longest = folders.root() + '/' + QString(200, u'W');
        folders.useUser(longest);
        const ExtensionFiles own(longest), installed(folders.system());
        check(otherVersion);
    }
    test.gnome.set(PlayedGnome::Inactive, false);
    check(waiting);
    test.gnome.areAllOn = false;
    check(waiting);
    test.recording->setDesktopConnected(false);
    REQUIRE(eventually([&] { return test.child("extensionOlder")->isVisible(); }));
    QTest::qWait(50);
    const auto* older = test.child<Label>("extensionOlder");
    CHECK(older->height() >= older->heightForWidth(older->width()));
    CHECK(test.window->size() == test.window->minimumSize());
}
