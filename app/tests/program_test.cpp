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
