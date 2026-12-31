#include "format_names.hpp"
#include "paste_fixture.hpp"
#include "plain_paste.hpp"
#include "played_paste.hpp"
#include "recording_fixture.hpp"
#include "service_fixture.hpp"

#include <catch2/generators/catch_generators.hpp>

#include <QClipboard>
#include <QDeadlineTimer>

#include <csignal>
#include <cstdlib>
#include <memory>

#include <xcb/xcb.h>

using namespace clip;
using namespace clip::test;

namespace {

const QString notInHistory = QStringLiteral("Этой копии нет в истории, вставить без оформления нельзя");
const QStringList formatted{"--text", "bold words", "--html", "<b>bold words</b>"};
const QString ownMark = QString::fromLatin1(recorder::ownMark);

// The function with the real recorder; the test plays the window below and what becomes of the keys.
class PlainTest : public ClipRecording {
public:
    PlainTest()
    {
        desktop.below = PlayedPasteDesktop::target();
        plain = std::make_unique<app::PlainPaste>(*service, *recording, desktop, paste, app::Wording(app::Language::Russian));
    }
    ~PlainTest() { plain.reset(); }

    QStringList told() const
    {
        QStringList result;
        for (const PlayedNotifications::Told& one : notifications.told)
            result << one.title;
        return result;
    }
    // Whether the function has nothing to paste, says so and changes nothing.
    [[nodiscard]] bool refuses(const QString& words = notInHistory)
    {
        const auto before = pasted();
        const QStringList expected = told() << words;
        const QStringList sent = desktop.sent;
        plain->start();
        const bool isTold = eventually([&] { return told() == expected; });
        QTest::qWait(100);
        return isTold && told() == expected && desktop.sent == sent && pasted() == before;
    }
    // Whether it has sent so many keys by now, and this is on the clipboard.
    [[nodiscard]] bool hasPasted(const QByteArray& text, int times = 1)
    {
        if (!eventually([&] { return desktop.sent.size() == times; }))
            return false;
        const auto found = pasted(); // as the program below would
        return found.value("text/plain") == text && !found.contains("text/html") && found.contains(ownMark);
    }
    void replaceHistory()
    {
        bool isDone = false;
        service->replaceDamaged(service.get(), [&](const Result<app::Opening>& result) { isDone = result.ok(); });
        REQUIRE(eventually([&] { return isDone; }));
    }

    PlayedNotifications notifications;
    PlayedPasteDesktop desktop;
    app::Paste paste{desktop, {.limitMs = 5'000, .againMs = 10}}; // pasted() is the program below, and slow
    std::unique_ptr<app::PlainPaste> plain;
};

void callFunction()
{
    QDBusMessage call = QDBusMessage::createMethodCall("org.clip.Clip", "/org/clip/Clip", "org.freedesktop.Application", "ActivateAction");
    call << QStringLiteral("paste-plain") << QVariantList() << QVariantMap();
    REQUIRE(QDBusConnection::sessionBus().call(call).type() == QDBusMessage::ReplyMessage);
}

} // namespace

TEST_CASE("Present copy is pasted without formatting")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    PastingClip test(desktop, {});
    PasteTarget target(desktop);
    const auto checkArrived = [&] {
        CHECK(target.gets("bold words"));
        CHECK(target.count("<b>bold words</b>") == 0);
        const auto found = pasted();
        CHECK(found.value("text/plain") == "bold words");
        CHECK(found.contains(ownMark));
        CHECK_FALSE(found.contains("text/html"));
    };
    {
        const Offering offer(formatted);
        test.clip.command({"--paste-plain"});
        checkArrived();
    }
    test.clip.command({});
    REQUIRE(target.becomesActive(false));
    QTest::qWait(500); // until the list is there
    desktop.press({"ctrl+c"});
    REQUIRE(eventually([] { return pasted().contains("text/html"); }));
    target.activate();
    REQUIRE(target.becomesActive());
    target.forget();
    test.clip.command({"--paste-plain"});
    checkArrived();
    QTest::qWait(1'200);
    CHECK(test.told().isEmpty());
    CHECK(test.clip.titles() == QStringList{"bold words"});
}

TEST_CASE("Refill that must not be read cannot be pasted")
{
    PlainTest test;
    auto offer = std::make_unique<Offering>(formatted);
    test.wait(1);
    test.recording->setRules({.excluded = {"org.example.secret"}}); // which may have copied before
    offer.reset();
    Offering refill(formatted + QStringList{"--format", "application/x-kde-onlyReplaceEmpty=1"});
    QTest::qWait(300);
    test.plain->start(); // not refuses(): that reads the clipboard itself
    const QStringList told(QStringLiteral("Программа, из которой скопировано, закрыта. Содержимое вернула Plasma, и Clip его не читает: оно может быть из исключённой "
                       u"программы или скопировано во время паузы. Скопируйте ещё раз или выберите запись в Clip"));
    CHECK(eventually([&] { return test.told() == told; }));
    QTest::qWait(100);
    CHECK(test.told() == told);
    CHECK(test.desktop.sent.isEmpty());
    CHECK(refill.requests() == QByteArrayList{});
    CHECK(pasted().contains("text/html")); // still what Plasma put there
}

TEST_CASE("Copy made just before the function")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    PastingClip test(desktop, {"the one before"}, "paste-own-keys=50");
    PasteTarget target(desktop, {"--takes", "text"});
    int count = 0;
    for (const int ms : {0, 5, 50}) {
        for (int i = 0; i < 20; ++i) {
            const QByteArray text = "text " + QByteArray::number(++count);
            INFO(ms << " ms, " << text.toStdString());
            const Offering offer({"--text", QString::fromLatin1(text), "--html", "<b>" + QString::fromLatin1(text) + "</b>"});
            if (ms > 0)
                QTest::qWait(ms);
            callFunction();
            const bool isThere = target.gets(text);
            INFO("told: " << test.told().join(u'|').toStdString() << ", pasted: " << target.pasted().size());
            REQUIRE(isThere);
            REQUIRE(target.pasted().size() == count);
            QTest::qWait(100); // until the function may be called again
        }
    }
    CHECK(test.told().isEmpty());
}

TEST_CASE("Present copy is not in the history")
{
    PlainTest test;
    SECTION("nothing is on the clipboard") { CHECK(test.refuses()); }
    SECTION("a password")
    {
        const Offering before({"--text", "before"});
        test.wait(1);
        const Offering offer({"--text", "hunter2", "--mark", "secret"});
        CHECK(test.refuses());
    }
    SECTION("copied during a pause")
    {
        const Offering before({"--text", "before"});
        test.wait(1);
        test.recording->setPaused(true);
        const Offering offer({"--text", "private"});
        QTest::qWait(300);
        CHECK(test.refuses());
        test.recording->setPaused(false);
        QTest::qWait(300);
        CHECK(test.refuses());
        CHECK(test.titles() == QStringList{"before"});
    }
    SECTION("the recorder does not run")
    {
        const Offering offer(formatted);
        test.wait(1);
        REQUIRE(::kill(static_cast<pid_t>(test.recording->recorderPid()), SIGKILL) == 0);
        REQUIRE(eventually([&] { return test.recording->recorderPid() == 0; }));
        test.plain->start(); // before the next one runs
        CHECK(eventually([&] { return test.told() == QStringList{notInHistory}; }, 300));
        CHECK(test.desktop.sent.isEmpty());
        CHECK(pasted().contains("text/html"));
    }
    SECTION("the recorder ends while it is asked")
    {
        const Offering offer(formatted);
        test.wait(1);
        const auto pid = static_cast<pid_t>(test.recording->recorderPid());
        REQUIRE(::kill(pid, SIGSTOP) == 0);
        test.plain->start();
        QTest::qWait(200);
        CHECK(test.told().isEmpty());
        REQUIRE(::kill(pid, SIGKILL) == 0);
        CHECK(eventually([&] { return test.told() == QStringList{notInHistory}; }, 500));
        CHECK(test.desktop.sent.isEmpty());
        CHECK(pasted().contains("text/html"));
    }
    SECTION("the recorder does not answer")
    {
        const Offering offer(formatted);
        test.wait(1);
        const auto pid = static_cast<pid_t>(test.recording->recorderPid());
        REQUIRE(::kill(pid, SIGSTOP) == 0);
        CHECK(test.refuses());
        REQUIRE(::kill(pid, SIGCONT) == 0);
        QTest::qWait(300);
        CHECK(test.told().size() == 1); // its late answer means nothing
        CHECK(test.desktop.sent.isEmpty());
    }
    SECTION("the copy cannot be saved")
    {
        Database other(test.file.path(), SQLITE_OPEN_READWRITE);
        other.exec("BEGIN IMMEDIATE");
        const Offering offer(formatted);
        REQUIRE(eventually([&] { return test.copies.size() == 1; }));
        CHECK(test.refuses());
        other.exec("ROLLBACK");
    }
    SECTION("the copy is cleared before it is saved")
    {
        Occupied store(*test.service);
        const Offering before({"--text", "before"});
        REQUIRE(eventually([&] { return test.copies.size() == 1; }));
        const Offering offer(formatted);
        REQUIRE(eventually([&] { return test.copies.size() == 2; }));
        test.plain->start();
        QTest::qWait(200);
        CHECK(test.told().isEmpty());
        test.recording->forget({}, QDateTime::currentMSecsSinceEpoch());
        CHECK(eventually([&] { return test.told() == QStringList{notInHistory}; }, 300)); // at once
        store.release();
        CHECK(test.desktop.sent.isEmpty());
    }
    SECTION("the entry has been deleted")
    {
        const Offering offer(formatted);
        test.wait(1);
        bool isRemoved = false;
        test.service->remove({test.listed().first().id}, test.service.get(), [&](const Result<qint64>& result) { isRemoved = result.ok(); });
        REQUIRE(eventually([&] { return isRemoved; }));
        CHECK(test.refuses());
    }
    SECTION("the history has been replaced")
    {
        const bool isOwn = GENERATE(true, false);
        INFO(isOwn);
        const Offering offer(formatted);
        test.wait(1);
        if (isOwn) {
            test.plain->start();
            REQUIRE(test.hasPasted("bold words"));
            QTest::qWait(600);
        }
        test.replaceHistory();
        // Its numbers begin again.
        test.inStore([](HistoryStore& store) { REQUIRE(store.add(textCopy("another one"))); });
        CHECK(test.refuses());
        QApplication::clipboard()->clear(); // else the next recorder finds the entry there
    }
}

TEST_CASE("Present copy has no plain text")
{
    PlainTest test;
    const Offering offer({"--png", "20x10"});
    test.wait(1);
    CHECK(test.refuses("В этой записи нет простого текста"));
}

TEST_CASE("Present copy is saved a little later")
{
    PlainTest test;
    Occupied store(*test.service);
    const Offering offer(formatted);
    REQUIRE(eventually([&] { return test.copies.size() == 1; }));
    test.plain->start();
    QTest::qWait(300);
    CHECK(test.told().isEmpty());
    CHECK(test.desktop.sent.isEmpty());
    store.release();
    CHECK(test.hasPasted("bold words"));
}

TEST_CASE("Another copy while the present one is read")
{
    PlainTest test;
    const Offering first(formatted);
    test.wait(1);
    Occupied store(*test.service);
    test.plain->start();
    QTest::qWait(200);
    const Offering second({"--text", "newer words", "--html", "<i>newer words</i>"});
    REQUIRE(eventually([&] { return test.copies.size() == 2; }));
    store.release();
    CHECK(test.hasPasted("newer words"));
    CHECK(test.told().isEmpty());
}

TEST_CASE("Present copy after a restart of the recorder")
{
    PlainTest test;
    const Offering offer(formatted);
    test.wait(1);
    test.killRecorder();
    test.plain->start();
    CHECK(test.hasPasted("bold words"));
    CHECK(test.titles() == QStringList{"bold words"});
}

TEST_CASE("Function without a program to paste into")
{
    PlainTest test;
    const Offering offer(formatted);
    test.wait(1);
    test.desktop.below.reset();
    test.plain->start();
    CHECK(eventually([&] { return test.told() == QStringList{"Скопировано. Нажмите Ctrl+V"}; }));
    CHECK(test.desktop.sent.isEmpty());
    const auto found = pasted();
    CHECK(found.value("text/plain") == "bold words");
    CHECK_FALSE(found.contains("text/html"));
}

TEST_CASE("Function that is called again by its own keys")
{
    SECTION("within half a second")
    {
        PlainTest test;
        const Offering offer(formatted);
        test.wait(1);
        test.plain->start();
        REQUIRE(eventually([&] { return test.desktop.sent.size() == 1; }));
        test.plain->start();
        CHECK(test.hasPasted("bold words"));
        QTest::qWait(600);
        test.plain->start();
        CHECK(test.hasPasted("bold words", 2));
        CHECK(test.told().isEmpty());
    }
    SECTION("bound by hand to Ctrl+V on X11")
    {
        Desktop desktop(false);
        PastingClip test(desktop, {});
        PasteTarget target(desktop);
        const Offering offer(formatted);
        REQUIRE(test.clip.has({"bold words"}));
        const std::unique_ptr<xcb_connection_t, decltype(&xcb_disconnect)> x(xcb_connect(nullptr, nullptr), &xcb_disconnect);
        REQUIRE(xcb_connection_has_error(x.get()) == 0);
        const xcb_window_t root = xcb_setup_roots_iterator(xcb_get_setup(x.get())).data->root;
        const xcb_void_cookie_t grab = xcb_grab_key_checked(x.get(), 0, root, XCB_MOD_MASK_CONTROL, 55, XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC);
        REQUIRE(xcb_request_check(x.get(), grab) == nullptr);
        desktop.press({"ctrl+v"});
        int calls = 0;
        for (const QDeadlineTimer end(6'000); !end.hasExpired(); QTest::qWait(10)) {
            while (const std::unique_ptr<xcb_generic_event_t, decltype(&std::free)> event{xcb_poll_for_event(x.get()), &std::free}) {
                if ((event->response_type & 0x7f) != XCB_KEY_PRESS)
                    continue;
                ++calls;
                test.clip.command({"--paste-plain"});
            }
        }
        CHECK(calls == 2); // by the user and by the keys of Clip
        CHECK(test.told() == QStringList{"Скопировано. Нажмите Ctrl+V"});
        CHECK(target.pasted().isEmpty());
    }
}

TEST_CASE("Pasting by a hotkey with Ins")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland, {.hasShortcuts = true});
    const WrittenSettings settings("hotkeys/plainKeys", "Meta+Ins"); // Plasma keeps its own
    PastingClip test(desktop, {}, {}, settings.environment());
    if (isWayland) {
        QTest::qWait(1'000); // until Clip has registered its functions
        setInPlasma("paste-plain", QKeySequence("Meta+Ins"));
    }
    PasteTarget target(desktop, {"--desktop-file", "org.gnome.Ptyxis", "--insert"});
    const Offering offer(formatted);
    REQUIRE(eventually([&] { return test.clip.titles() == QStringList{"bold words"}; }));
    for (const QStringList& keys : {QStringList{"meta+insert"}, QStringList{"down:meta", "down:insert", "up:meta", "wait:500", "up:insert"}}) {
        INFO(keys.join(' ').toStdString());
        target.forget();
        desktop.press(keys);
        CHECK(target.gets("bold words"));
        QTest::qWait(1'200);
        INFO("keys: " << target.keys().join(", ").toStdString());
        CHECK(target.count("bold words") == 1);
        CHECK(target.count("<b>bold words</b>") == 0);
        CHECK(test.told().isEmpty());
        QTest::qWait(300);
    }
}

TEST_CASE("Function without a running Clip")
{
    Desktop desktop(false);
    PastingClip test(desktop, {"alpha"});
    test.clip.end();
    const Offering offer({"--text", "beta", "--html", "<b>beta</b>"});
    test.clip.process.setProcessEnvironment(test.clip.environment);
    test.clip.process.start(test.clip.clipProgram(), {"--paste-plain"});
    CHECK(test.tells(notInHistory));
    CHECK(test.clip.windows().isEmpty());
    CHECK(pasted().contains("text/html"));
    CHECK(eventually([&] { return test.clip.isRecording(); }, 10'000)); // it stays
}

TEST_CASE("Plain key still pastes")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    const WrittenSettings settings("program/choice", "copy");
    PastingClip test(desktop, {}, {}, settings.environment());
    PasteTarget target(desktop);
    const Offering offer(formatted);
    REQUIRE(eventually([&] { return test.clip.titles() == QStringList{"bold words"}; }));
    // The program follows the setting: Enter only copies.
    test.choose(target);
    CHECK(test.tells("Скопировано. Нажмите Ctrl+V"));
    REQUIRE(target.becomesActive());
    QTest::qWait(1'200);
    CHECK(target.keys().isEmpty());
    CHECK(target.pasted().isEmpty());
    test.clip.command({"--paste-plain"});
    CHECK(target.gets("bold words"));
    CHECK(target.count("<b>bold words</b>") == 0);
    CHECK_FALSE(pasted().contains("text/html"));
    CHECK(test.told().size() == 1);
}
