#include "helpers.hpp"
#include "program.hpp"
#include "window_fixture.hpp"

#include <QClipboard>
#include <QDBusConnection>
#include <QDBusConnectionInterface>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

const QString busName = QStringLiteral("org.clip.Clip");

bool isOnBus()
{
    return QDBusConnection::sessionBus().interface()->isServiceRegistered(busName);
}

} // namespace

TEST_CASE("Second start shows the window")
{
    const HistoryFile file;
    prepare(file, [](HistoryStore& store) { REQUIRE(store.add(textCopy("a"))); });
    ClipApp first(file.path(), Language::Russian);
    QSignalSpy finished(&first, &ClipApp::finished);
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

    // Closed: it still runs because of the copied data, and opens afresh.
    QTest::keyClick(window.findChild<QLineEdit*>("search"), Qt::Key_Return);
    REQUIRE(eventually([] { return QApplication::clipboard()->ownsClipboard(); }));
    window.close();
    QTest::qWait(100);
    CHECK_FALSE(window.isVisible());
    startAgain();
    CHECK(eventually([&] { return window.isVisible() && window.isActiveWindow(); }));
    CHECK(window.findChild<QLineEdit*>("search")->text() == u"");
    CHECK(finished.isEmpty());
}

TEST_CASE("Copied data outlives the window")
{
    const HistoryFile file;
    prepare(file, [](HistoryStore& store) { REQUIRE(store.add(textCopy("kept"))); });
    auto program = std::make_unique<ClipApp>(file.path(), Language::Russian);
    QSignalSpy finished(program.get(), &ClipApp::finished);
    REQUIRE(program->start() == ClipApp::Start::Running);
    REQUIRE(eventually([&] { return program->window().isUpToDate(); }));
    // Closed at once, while the entry is still being read.
    QTest::keyClick(program->window().findChild<QLineEdit*>("search"), Qt::Key_Return);
    program->window().close();
    CHECK(pasted().value("text/plain") == "kept");
    QTest::qWait(300);
    CHECK(finished.isEmpty());
    CHECK(isOnBus());

    const OtherCopy other("other");
    CHECK(eventually([&] { return finished.size() == 1; }));
    CHECK_FALSE(isOnBus());
}

TEST_CASE("Program ends with the window")
{
    OtherProgram program(thisProgram(), {"--open-and-close"});
    CHECK(program.wait() == 0);
    CHECK(program.errors() == "");
    CHECK_FALSE(isOnBus());
}

TEST_CASE("Window closes during a running store call")
{
    const HistoryFile file;
    ClipApp program(file.path(), Language::Russian);
    QSignalSpy finished(&program, &ClipApp::finished);
    REQUIRE(program.start() == ClipApp::Start::Running);
    REQUIRE(eventually([&] { return program.window().isUpToDate(); }));
    std::atomic<bool> runs = false;
    program.service().occupy([&](HistoryStore*) {
        runs = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2'000));
        runs = false;
    });
    REQUIRE(eventually([&] { return runs.load(); }));
    program.window().close();
    CHECK(eventually([&] { return finished.size() == 1; }, 1'500));
    CHECK(runs);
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
