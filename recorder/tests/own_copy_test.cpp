#include "recording_fixture.hpp"

#include "main_window.hpp"

#include <QClipboard>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QStandardPaths>

using namespace clip;
using namespace clip::app;
using namespace clip::handover;
using namespace clip::test;

namespace {

class RecordingClip : public ClipRecording {
public:
    RecordingClip() : ClipRecording(Later) {}
    ~RecordingClip() { window.reset(); }
    void open()
    {
        create();
        window = std::make_unique<MainWindow>(*service, m_scheme, Wording(Language::English), [] { return QDateTime::currentDateTime(); },
                                              MainWindow::Timings());
        window->attach(*recording);
        QObject::connect(window.get(), &MainWindow::closed, recording.get(), &Recording::windowClosed, Qt::QueuedConnection);
        window->openHistory();
        window->showFresh();
        REQUIRE(eventually([&] { return window->isUpToDate(); }));
    }
    template <class T>
    T* child(const char* name) { return window->findChild<T*>(QString::fromLatin1(name)); }

    std::unique_ptr<MainWindow> window;

private:
    AppearanceSource m_scheme;
};

} // namespace

TEST_CASE("Own copy is not recorded")
{
    RecordingClip clip;
    {
        const auto store = clip.file.open();
        REQUIRE(store->add(formattedCopy("first", "<b>first</b>")));
        REQUIRE(store->add(formattedCopy("second", "<b>second</b>")));
    }
    clip.open();
    REQUIRE(eventually([&] { return clip.isReady; }, 10'000));
    const QList<EntrySummary> before = clip.listed();
    QTest::keyClick(clip.child<QLineEdit>("search"), Qt::Key_Down);
    int copied = 0;
    for (const auto modifier : {Qt::NoModifier, Qt::ShiftModifier}) {
        QTest::keyClick(clip.child<QLineEdit>("search"), Qt::Key_Return, modifier);
        ++copied;
        REQUIRE(eventually([&] { return clip.results.size() == copied; }));
        QTest::qWait(200);
        CHECK(QApplication::clipboard()->text() == u"first");
    }
    CHECK(clip.results == QList<ReadingResult>(2, ReadingResult::NotACopy));
    CHECK(clip.readings == 2); // for the marks; the content was not asked for
    CHECK(clip.copies.isEmpty());
    CHECK(clip.listed() == before);
}

TEST_CASE("Unsupported desktop")
{
    // As in a Wayland session without the protocols: the display is not one whose clipboard can be watched, and an X11
    // display is there too.
    RecordingClip clip;
    clip.settings.platform = "offscreen";
    qputenv("XDG_CURRENT_DESKTOP", "sway");
    clip.open();
    CHECK(eventually([&] { return clip.recording->state() == Recording::State::Unsupported; }, 10'000));
    CHECK(clip.child<QLabel>("recordingState")->text() == u"Recording is not supported on this desktop");
    Offering offer({"--text", "text"});
    QTest::qWait(1'500);
    CHECK(offer.requests().isEmpty());
    CHECK(clip.recording->recorderPid() == 0); // it has ended and is not started again
    CHECK(clip.recording->state() == Recording::State::Unsupported);
    CHECK(clip.listed().isEmpty());
    qunsetenv("XDG_CURRENT_DESKTOP");
}

// The test display is one.
TEST_CASE("GNOME on X11 needs no extension")
{
    RecordingClip clip;
    qputenv("XDG_CURRENT_DESKTOP", "ubuntu:GNOME");
    clip.open();
    CHECK(eventually([&] { return clip.recording->state() == Recording::State::On; }, 10'000));
    const Offering offer({"--text", "text"});
    CHECK(eventually([&] { return clip.titles() == QStringList{"text"}; }));
    CHECK(clip.child<QLabel>("recordingState")->text() == u"Recording is on");
    CHECK_FALSE(QFileInfo::exists(QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + "/clip/extension.sock"));
    for (const QLabel* label : clip.window->findChildren<QLabel*>())
        CHECK_FALSE((label->isVisible() && label->text().contains("extension")));
    qunsetenv("XDG_CURRENT_DESKTOP");
}

TEST_CASE("Recorder that keeps crashing is started by the button")
{
    RecordingClip clip;
    clip.open();
    for (int i = 0; i < 4; ++i) {
        REQUIRE(eventually([&] { return clip.isReady; }, 10'000));
        clip.isReady = false;
        REQUIRE(::kill(static_cast<pid_t>(clip.recording->recorderPid()), SIGKILL) == 0);
        REQUIRE(eventually([&] { return clip.recording->recorderPid() == 0; }));
    }
    CHECK(eventually([&] { return clip.child<QLabel>("recorderGone")->isVisible(); }));
    CHECK(clip.child<QLabel>("recordingState")->text() == u"Recording does not work: the recording program does not start");
    QTest::mouseClick(clip.child<QPushButton>("recorderGoneButton"), Qt::LeftButton);
    CHECK(eventually([&] { return clip.isReady; }, 10'000));
    CHECK_FALSE(clip.child<QLabel>("recorderGone")->isVisible());
    CHECK(clip.child<QLabel>("recordingState")->text() == u"Recording is on");
    const Offering offer({"--text", "text"});
    CHECK(eventually([&] { return clip.titles() == QStringList{"text"}; }));
}
