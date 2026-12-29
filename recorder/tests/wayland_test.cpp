#include "kwin.hpp"
#include "recording_fixture.hpp"
#include "x11_mark.hpp"

#include <xcb/xcb.h>

using namespace clip;
using namespace clip::handover;
using namespace clip::test;

TEST_CASE("KDE Wayland with the older protocol")
{
    const KWin kwin;
    ClipRecording reading;
    const Offering text({"--text", "from Wayland"});
    reading.wait(1);
    CHECK(reading.newest().summary.title == u"from Wayland");
    const Offering picture({"--png", "40x30"});
    reading.wait(2);
    CHECK(reading.newest().summary.imageSize == QSize(40, 30));

    kwin.useX11();
    const Offering x11Text({"--text", "from X11"});
    reading.wait(3);
    CHECK(reading.newest().summary.title == u"from X11");
    const Offering x11Picture({"--png", "50x30"});
    reading.wait(4);
    CHECK(reading.newest().summary.imageSize == QSize(50, 30));
    CHECK(reading.listed().size() == 4);
    CHECK(reading.problems.isEmpty());
}

TEST_CASE("Password on Wayland")
{
    const KWin kwin;
    ClipRecording reading;
    Offering password({"--text", "hunter2", "--mark", "secret"});
    reading.wait(1);
    CHECK(password.requests() == QByteArrayList{"x-kde-passwordManagerHint"});
    CHECK(reading.results.first() == ReadingResult::KeptOut);
    CHECK(reading.listed().isEmpty());
    reading.killRecorder(); // the next one finds it on the clipboard
    CHECK(password.requests().size() == 1);
    CHECK(reading.listed().isEmpty());
}

TEST_CASE("Password of an X11 program on Wayland")
{
    const KWin kwin; // up to version 6.5 it does not pass the mark on
    ClipRecording reading;
    const auto resultsAre = [&](int count) { return eventually([&] { return reading.results.size() == count; }, 10'000); };
    kwin.useX11();
    Offering password({"--text", "hunter2", "--mark", "secret"});
    REQUIRE(resultsAre(1));
    CHECK(password.requests() == QByteArrayList{"x-kde-passwordManagerHint"});
    CHECK(reading.results.last() == ReadingResult::KeptOut);
    kwin.useWayland();
    reading.killRecorder(); // the next one finds it on the clipboard
    QTest::qWait(500);
    CHECK_FALSE(password.requests().contains("text/plain;charset=utf-8"));
    CHECK(reading.listed().isEmpty());

    // The X11 program still has the clipboard of the X11 programs, but this copy is not its own.
    const Offering next({"--text", "next"});
    REQUIRE(eventually([&] { return reading.titles() == QStringList{"next"}; }));

    kwin.useX11();
    Offering unreadable({"--text", "hunter3", "--mark", "secret", "--silent", "x-kde-passwordManagerHint"});
    QTest::qWait(2'500);
    CHECK_FALSE(unreadable.requests().contains("text/plain;charset=utf-8"));
    CHECK(reading.titles() == QStringList{"next"});
    const Offering ordinary({"--text", "no secret", "--mark", "public"});
    REQUIRE(eventually([&] { return reading.titles().value(0) == u"no secret"; }));
    CHECK(reading.listed().size() == 2);
}

TEST_CASE("Copy that the window manager repeats for X11 programs")
{
    // KWin does it with every copy of a Wayland program. Taken for one of an X11 program, it made the reader give up what it had read.
    struct Program {
        xcb_connection_t* x = xcb_connect(nullptr, nullptr);
        xcb_window_t root = xcb_setup_roots_iterator(xcb_get_setup(x)).data->root;
        ~Program() { xcb_disconnect(x); }
        xcb_window_t window() const
        {
            const xcb_window_t made = xcb_generate_id(x);
            xcb_create_window(x, XCB_COPY_FROM_PARENT, made, root, 0, 0, 1, 1, 0, XCB_WINDOW_CLASS_INPUT_ONLY, XCB_COPY_FROM_PARENT, 0, nullptr);
            return made;
        }
        xcb_atom_t atom(const QByteArray& name) const
        {
            const std::unique_ptr<xcb_intern_atom_reply_t, decltype(&std::free)> reply(
                xcb_intern_atom_reply(x, xcb_intern_atom(x, 0, static_cast<uint16_t>(name.size()), name.data()), nullptr), &std::free);
            return reply->atom;
        }
        void copy() const
        {
            xcb_set_selection_owner(x, window(), atom("CLIPBOARD"), XCB_CURRENT_TIME);
            std::free(xcb_get_input_focus_reply(x, xcb_get_input_focus(x), nullptr)); // the X server has done it
        }
    };
    const Program manager, program;
    const xcb_window_t named = manager.window();
    const xcb_atom_t check = manager.atom("_NET_SUPPORTING_WM_CHECK");
    xcb_change_property(manager.x, XCB_PROP_MODE_REPLACE, manager.root, check, XCB_ATOM_WINDOW, 32, 1, &named);
    manager.copy();

    recorder::X11Mark mark;
    CHECK_FALSE(mark.hasNewCopy());
    manager.copy();
    CHECK_FALSE(mark.hasNewCopy());
    CHECK(mark.copies() == 0);
    program.copy();
    CHECK(mark.hasNewCopy());
    CHECK(mark.copies() == 1);
    manager.copy();
    CHECK(mark.copies() == 1);

    xcb_delete_property(manager.x, manager.root, check);
    xcb_flush(manager.x);
}

TEST_CASE("Content kept out stays out on Wayland")
{
    const KWin kwin;
    ClipRecording reading;
    reading.recording->setPaused(true);
    QTest::qWait(200);
    Offering offer({"--text", "copied during the pause"});
    QTest::qWait(300);
    reading.recording->setPaused(false);
    QTest::qWait(300);
    reading.killRecorder();
    CHECK(offer.requests().isEmpty());
    CHECK(reading.listed().isEmpty());

    const Offering next({"--text", "next"});
    REQUIRE(eventually([&] { return reading.titles() == QStringList{"next"}; }));
}

TEST_CASE("Content present at the start on Wayland")
{
    const KWin kwin;
    Offering present({"--text", "before the start"});
    ClipRecording reading;
    reading.wait(1);
    CHECK(reading.titles() == QStringList{"before the start"});
    const qsizetype requests = present.requests().size();
    reading.killRecorder();
    QTest::qWait(500);
    CHECK(reading.titles() == QStringList{"before the start"});
    CHECK(present.requests().size() <= 2 * requests); // looked at once more, to find out whether it is new

    const Offering next({"--text", "after the start"});
    REQUIRE(eventually([&] { return reading.titles().value(0) == u"after the start"; }));
    CHECK(reading.listed().size() == 2);
}

TEST_CASE("Copies in quick succession on Wayland")
{
    const KWin kwin;
    ClipRecording reading;
    Offering offer({"--text", "text", "--rapid", "10", "300"});
    REQUIRE(eventually([&] { return offer.offers() == 10 && reading.titles().size() == 10; }, 10'000));
    CHECK(reading.titles().first() == u"text 10");
}

TEST_CASE("Programs that do not answer on Wayland")
{
    const KWin kwin;
    ClipRecording reading;
    {
        const Offering silent({"--text", "never", "--silent", "text/plain;charset=utf-8"});
        REQUIRE(eventually([&] { return reading.problems.contains(ProblemKind::NoAnswer); }, 20'000));
    }
    const Offering next({"--text", "next"});
    REQUIRE(eventually([&] { return reading.titles().value(0) == u"next"; }, 10'000));
}
