#include "helpers.hpp"
#include "program.hpp"
#include "window_fixture.hpp"

#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QMenu>

#include <catch2/generators/catch_generators.hpp>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

TEST_CASE("Second start shows the window")
{
    const HistoryFile file;
    prepare(file, [](HistoryStore& store) { REQUIRE(store.add(textCopy("a"))); });
    ClipApp first(file.path(), Language::Russian);
    REQUIRE(first.start() == ClipApp::Start::Running);
    MainWindow& window = first.window();
    REQUIRE(eventually([&] { return window.isUpToDate() && window.isActiveWindow(); }));
    const auto startAgain = [] {
        OtherProgram second(CLIP_PROGRAM, {});
        CHECK(second.wait() == 0);
        CHECK(second.errors() == "");
    };

    // Open: only brought forward, with the search as it is.
    typeInto(window.findChild<QLineEdit*>("search"), "a");
    QWidget above;
    above.setGeometry(window.geometry());
    above.show();
    REQUIRE(QTest::qWaitForWindowActive(&above));
    startAgain();
    CHECK(eventually([&] { return window.isActiveWindow(); }));
    CHECK(window.findChild<QLineEdit*>("search")->text() == u"a");
    window.showMinimized();
    REQUIRE(eventually([&] { return window.isMinimized(); }));
    startAgain();
    CHECK(eventually([&] { return !window.isMinimized() && window.isActiveWindow(); }));

    // Closed: it opens afresh.
    window.close();
    QTest::qWait(100);
    CHECK_FALSE(window.isVisible());
    startAgain();
    CHECK(eventually([&] { return window.isVisible() && window.isActiveWindow(); }));
    CHECK(window.findChild<QLineEdit*>("search")->text() == u"");
}

namespace {

// Only the program itself keeps a pointer to it.
QuickWindow* quickWindow()
{
    for (QWidget* window : QApplication::topLevelWidgets()) {
        if (auto* quick = qobject_cast<QuickWindow*>(window))
            return quick;
    }
    FAIL("no small window");
    return nullptr;
}

} // namespace

TEST_CASE("Small window by command")
{
    const HistoryFile file;
    prepare(file, [](HistoryStore& store) { REQUIRE(store.add(textCopy("a"))); });
    ClipApp first(file.path(), Language::Russian);
    REQUIRE(first.start(ClipApp::Show::Nothing) == ClipApp::Start::Running);
    QuickWindow* quick = quickWindow();
    const auto command = [](const QStringList& arguments) {
        OtherProgram second(CLIP_PROGRAM, arguments);
        CHECK(second.wait() == 0);
        CHECK(second.errors() == "");
    };
    command({"--quick"});
    REQUIRE(eventually([&] { return quick->isVisible() && quick->isUpToDate() && quick->isActiveWindow(); }));
    CHECK(quick->findChild<EntryView*>("quickList")->model()->rowCount() == 1);
    CHECK_FALSE(first.window().isVisible());
    command({"--background", "--quick"}); // it is a hotkey for some users
    CHECK(eventually([&] { return !quick->isVisible(); }));

    // Many times quickly. An even number ends as it began.
    for (int i = 0; i < 20; ++i) {
        first.toggleQuick();
        if (i % 3 == 0)
            QTest::qWait(i);
    }
    QTest::qWait(200);
    CHECK_FALSE(quick->isVisible());
    command({"--quick"});
    REQUIRE(eventually([&] { return quick->isVisible() && quick->isUpToDate() && quick->isActiveWindow(); }));
    CHECK(quick->findChild<EntryView*>("quickList")->model()->rowCount() == 1);
}

TEST_CASE("Small window by command starts Clip")
{
    const HistoryFile file;
    prepare(file, [](HistoryStore& store) { REQUIRE(store.add(textCopy("a"))); });
    ClipApp first(file.path(), Language::Russian);
    REQUIRE(first.start(ClipApp::Show::Quick) == ClipApp::Start::Running);
    QuickWindow* quick = quickWindow();
    REQUIRE(eventually([&] { return quick->isUpToDate() && quick->isActiveWindow(); }));
    CHECK(quick->findChild<EntryView*>("quickList")->model()->rowCount() == 1);
    CHECK_FALSE(first.window().isVisible());
}

TEST_CASE("Tab opens the whole history")
{
    const HistoryFile file;
    prepare(file, [](HistoryStore& store) {
        for (const char* text : {"договор 1", "договор 2", "прочее"})
            REQUIRE(store.add(textCopy(QString::fromUtf8(text))));
    });
    ClipApp clip(file.path(), Language::Russian);
    REQUIRE(clip.start(ClipApp::Show::Nothing) == ClipApp::Start::Running);
    MainWindow& window = clip.window();
    const bool isOpen = GENERATE(false, true);
    if (isOpen) { // with a search of its own
        window.showFresh();
        REQUIRE(eventually([&] { return window.isUpToDate() && window.isActiveWindow(); }));
        typeInto(window.findChild<QLineEdit*>("search"), "прочее");
    }
    clip.toggleQuick();
    QuickWindow* quick = quickWindow();
    REQUIRE(eventually([&] { return quick->isUpToDate() && quick->isActiveWindow(); }));
    typeInto(quick->findChild<QLineEdit*>("quickSearch"), "договор");
    QTest::keyClick(quick->findChild<QLineEdit*>("quickSearch"), Qt::Key_Tab);
    CHECK_FALSE(quick->isVisible());
    REQUIRE(eventually([&] { return window.isActiveWindow() && window.isUpToDate(); }));
    CHECK(window.findChild<QLineEdit*>("search")->text() == u"договор");
    CHECK(window.findChild<EntryView*>("list")->model()->rowCount() == 2);
}

TEST_CASE("Damaged history is replaced when the small window closes")
{
    const QTemporaryDir runtime;
    qputenv("XDG_RUNTIME_DIR", runtime.path().toUtf8());
    const HistoryFile file;
    prepare(file, [](HistoryStore& store) {
        for (int i = 0; i < 30; ++i)
            REQUIRE(store.add(textCopy(QString("entry %1 ").arg(i) + QString(20'000, u'x'))));
    });
    Recording::Settings settings;
    settings.recorder = QStringLiteral(CLIP_RECORDER);
    settings.adoptMs = 0;
    ClipApp clip(file.path(), Language::Russian, settings);
    REQUIRE(clip.start(ClipApp::Show::Quick) == ClipApp::Start::Running);
    QuickWindow* quick = quickWindow();
    REQUIRE(eventually([&] { return quick->isUpToDate() && clip.recording().recorderPid() > 0; }, 10'000));
    std::atomic<bool> isForgotten = false;
    clip.service().occupy([&](HistoryStore* store) {
        StoreAccess::database(*store).exec("PRAGMA shrink_memory");
        isForgotten = true;
    });
    REQUIRE(eventually([&] { return isForgotten.load(); }));
    overwrite(file.path(), 4'096, QByteArray(bytesOf(file.path()).size() - 4'096, '\xff'));
    const OtherCopy other("other");
    REQUIRE(eventually([&] { return clip.recording().trouble() == StoreError::Damaged; }, 10'000));
    QTest::qWait(300);
    CHECK(clip.recording().trouble() == StoreError::Damaged); // not under the open window
    quick->close();
    CHECK(eventually([&] { return !clip.recording().trouble() && clip.recording().waitingCopies() == 0; }));
}

TEST_CASE("Closing the window keeps recording")
{
    const QTemporaryDir runtime;
    qputenv("XDG_RUNTIME_DIR", runtime.path().toUtf8());
    const HistoryFile file;
    prepare(file, [](HistoryStore& store) { REQUIRE(store.add(textCopy("kept"))); });
    Recording::Settings settings;
    settings.recorder = QStringLiteral(CLIP_RECORDER);
    settings.adoptMs = 0;
    ClipApp program(file.path(), Language::Russian, settings);
    REQUIRE(program.start() == ClipApp::Start::Running);
    REQUIRE(eventually([&] { return program.window().isUpToDate() && program.recording().recorderPid() > 0; }, 10'000));
    // Closed at once, while the entry is still being read.
    QTest::keyClick(program.window().findChild<QLineEdit*>("search"), Qt::Key_Return);
    program.window().close();
    CHECK(pasted().value("text/plain") == "kept");

    const OtherCopy other("other");
    QSignalSpy saved(&program.recording(), &Recording::saved);
    REQUIRE(eventually([&] { return !saved.isEmpty() || program.recording().waitingCopies() == 0; }));
    QTest::qWait(300);
    CHECK(QDBusConnection::sessionBus().interface()->isServiceRegistered("org.clip.Clip"));
    program.activate({});
    REQUIRE(eventually([&] { return program.window().isUpToDate(); }));
    CHECK(program.window().findChild<EntryView*>("list")->model()->index(0, 0).data(Qt::AccessibleTextRole).toString().contains("other"));
}

TEST_CASE("Running Clip that does not answer")
{
    QDBusConnection other = QDBusConnection::connectToBus(QDBusConnection::SessionBus, "other");
    REQUIRE(other.registerService("org.clip.Clip"));
    OtherProgram program(CLIP_PROGRAM, {});
    CHECK(program.wait() == 1);
    CHECK(program.errors() == "clip: Clip is running but does not answer\n");
    other.unregisterService("org.clip.Clip");
    QDBusConnection::disconnectFromBus("other");
}

TEST_CASE("Start without a session bus")
{
    OtherProgram program(CLIP_PROGRAM, {}, {"DBUS_SESSION_BUS_ADDRESS", "XDG_RUNTIME_DIR"});
    CHECK(program.wait() == 1);
    CHECK(program.errors().contains("clip: "));
}

TEST_CASE("Settings open in each way")
{
    const HistoryFile file;
    const auto windows = [] {
        int count = 0;
        for (const QWidget* window : QApplication::topLevelWidgets())
            count += window->objectName() == u"settings" && window->isVisible();
        return count;
    };
    SECTION("while Clip runs")
    {
        ClipApp clip(file.path(), Language::Russian);
        REQUIRE(clip.start() == ClipApp::Start::Running);
        MainWindow& window = clip.window();
        const auto opens = [&] {
            return eventually([&] { return windows() == 1 && clip.settingsWindow()->isActiveWindow(); });
        };
        for (int way = 0; way < 3; ++way) {
            INFO("way " << way);
            REQUIRE(eventually([&] { return window.isUpToDate() && window.isActiveWindow(); }));
            const auto open = [&] {
                if (way == 0) {
                    window.findChild<QPushButton*>("menu")->click();
                    auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
                    REQUIRE(menu);
                    menu->findChild<QAction*>("settings")->trigger();
                    menu->close();
                } else if (way == 1) {
                    QTest::keyClick(window.findChild<QLineEdit*>("search"), Qt::Key_Comma, Qt::ControlModifier);
                } else {
                    OtherProgram second(CLIP_PROGRAM, {"--background", "--settings"}); // the settings win
                    CHECK(second.wait() == 0);
                    CHECK(second.errors() == "");
                }
            };
            open();
            CHECK(opens());
            window.activateWindow();
            REQUIRE(QTest::qWaitForWindowActive(&window));
            open(); // the same one comes forward
            CHECK(opens());
            QTest::keyClick(clip.settingsWindow(), Qt::Key_Escape);
            CHECK(eventually([&] { return windows() == 0 && !clip.settingsWindow(); }));
            CHECK(QDBusConnection::sessionBus().interface()->isServiceRegistered("org.clip.Clip"));
            window.activateWindow();
        }
    }
    SECTION("while it does not run")
    {
        ClipApp clip(file.path(), Language::Russian);
        REQUIRE(clip.start(ClipApp::Show::Settings) == ClipApp::Start::Running);
        CHECK(eventually([&] { return windows() == 1 && clip.settingsWindow()->isActiveWindow(); }));
        CHECK_FALSE(clip.window().isVisible());
        clip.settingsWindow()->close();
        CHECK(eventually([&] { return windows() == 0; }));
        clip.openSettings();
        CHECK(eventually([&] { return windows() == 1; })); // Clip still runs
    }
}

TEST_CASE("Action of a newer Clip is refused")
{
    const HistoryFile file;
    ClipApp clip(file.path(), Language::Russian);
    REQUIRE(clip.start() == ClipApp::Start::Running);
    QDBusMessage call = QDBusMessage::createMethodCall("org.clip.Clip", "/org/clip/Clip", "org.freedesktop.Application", "ActivateAction");
    call << "later" << QVariantList() << QVariantMap();
    const QDBusPendingCall answer = QDBusConnection::sessionBus().asyncCall(call);
    REQUIRE(eventually([&] { return answer.isFinished(); }));
    CHECK(answer.isError());
    CHECK(answer.error().type() == QDBusError::InvalidArgs);
}

TEST_CASE("Damaged settings file is kept")
{
    const HistoryFile file;
    prepare(file, [](HistoryStore& store) { REQUIRE(store.add(textCopy("old", 1'000))); });
    const QTemporaryDir folder;
    const QString path = folder.path() + "/clip.conf";
    const QByteArray damaged = GENERATE(QByteArray(300, '\0'), QByteArray("this is no settings file\nat all\n"));
    {
        QFile conf(path);
        REQUIRE(conf.open(QIODevice::WriteOnly));
        REQUIRE(conf.write(damaged) == damaged.size());
    }
    ClipApp clip(file.path(), Language::Russian, {}, path);
    REQUIRE(clip.start() == ClipApp::Start::Running);
    REQUIRE(eventually([&] { return clip.window().isUpToDate(); }));

    // A second one leaves the file of the running one alone.
    ClipApp second(file.path(), Language::Russian, {}, path);
    QStringList kept = QDir(folder.path()).entryList({"clip.conf.damaged-*"});
    REQUIRE(kept.size() == 1);
    CHECK(bytesOf(folder.path() + '/' + kept.first()) == damaged);
    const auto* notice = clip.window().findChild<QLabel*>("settingsSetAside");
    REQUIRE(notice);
    CHECK(notice->isVisible());
    CHECK(notice->text().contains(kept.first()));
    CHECK(notice->text().startsWith("Файл настроек был повреждён. Он сохранён как "));

    CHECK((clip.retention().settings().keepRules() == KeepRules()));
    clip.retention().settings().include(knownManagers().first()); // the file is written again
    clip.retention().setKeepRules({.days = 30, .entries = 5});
    CHECK((Settings(path).keepRules() == KeepRules{.days = 30, .entries = 5}));
}
