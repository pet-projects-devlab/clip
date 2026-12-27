#include "helpers.hpp"
#include "program.hpp"
#include "window_fixture.hpp"

#include <QDBusConnection>
#include <QDBusConnectionInterface>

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
