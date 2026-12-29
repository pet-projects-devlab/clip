#include "extension_source.hpp"
#include "gnome_shell.hpp"
#include "main_window.hpp"
#include "recording_text.hpp"
#include "reader_fixture.hpp"
#include "recording_fixture.hpp"
#include "program_fixture.hpp"
#include "running_clip.hpp"

#include <QBuffer>
#include <QClipboard>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>

using namespace clip;
using namespace clip::handover;
using namespace clip::test;

namespace {

const QString textName = QStringLiteral("text/plain;charset=utf-8");
const QString editor = QStringLiteral("org.example.Editor"); // has a desktop entry in gnome/tests/programs

// Clip's recording in GNOME Shell.
class GnomeRecording : public ClipRecording {
public:
    explicit GnomeRecording(const GnomeShell& shell, const QStringList& excluded = {}) : ClipRecording(Later, shell.runtime())
    {
        rules.excluded = excluded;
        settings.platform = "wayland";
        settings.bus = shell.bus();
        start();
        QTest::qWait(300); // what is there already
    }
    // Where the extension does not work: does not wait for it.
    GnomeRecording(const GnomeShell& shell, app::Recording::State expected) : ClipRecording(Later, shell.runtime())
    {
        settings.platform = "wayland";
        settings.bus = shell.bus();
        create();
        window = std::make_unique<app::MainWindow>(*service, m_scheme, app::Wording(app::Language::Russian),
                                                   [] { return QDateTime::currentDateTime(); }, app::MainWindow::Timings());
        window->attach(*recording);
        QObject::connect(window.get(), &app::MainWindow::closed, recording.get(), &app::Recording::windowClosed, Qt::QueuedConnection);
        window->openHistory();
        window->showFresh();
        REQUIRE(eventually([&] { return recording->state() == expected && window->isUpToDate(); }, 10'000));
    }
    QString label(const char* name) const { return window->findChild<QLabel*>(QString::fromLatin1(name))->text(); }

private:
    app::AppearanceSource m_scheme;

public:
    std::unique_ptr<app::MainWindow> window;
};

// As the notes of the program, and of clip-offer, which shows one request for each format: that of the Shell itself.
void checkNotRequested(const GnomeShell& shell, Offering& offer, const QByteArray& name)
{
    CHECK(shell.requests().count(name) == 0);
    CHECK(offer.requests().count(name) <= 1);
}

void checkInNoFile(const QString& folder, const QByteArray& text)
{
    int files = 0;
    QDirIterator all(folder, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (all.hasNext()) {
        const QString file = all.next();
        ++files;
        INFO(file.toStdString());
        CHECK_FALSE(bytesOf(file).contains(text));
    }
    CHECK(files > 0);
}

} // namespace

TEST_CASE("Copies on GNOME are recorded")
{
    const GnomeShell shell;
    const GnomeRecording clip(shell);
    const auto isNewest = [&](EntryType type, qint64 before) {
        REQUIRE(eventually([&] { return !clip.listed().isEmpty() && clip.listed().first().type == type; }, 1'000));
        const Entry entry = clip.newest();
        CHECK(entry.summary.lastCopiedMs >= before);
        CHECK(entry.summary.lastCopiedMs <= QDateTime::currentMSecsSinceEpoch());
        return entry;
    };

    qint64 before = QDateTime::currentMSecsSinceEpoch();
    const Offering text({"--text", "Договор № 45", "--html", "<b>Договор № 45</b>", "--rtf", "{\\rtf1 45}"});
    Entry first = isNewest(EntryType::Text, before);
    std::ranges::sort(first.formats, {}, &Format::name); // Mutter has an order of its own
    CHECK(names(first.formats) == QByteArrayList{"text/html", textName.toUtf8(), "text/rtf"});
    CHECK((first.formats == QList<Format>{{"text/html", "<b>Договор № 45</b>"}, {textName.toUtf8(), "Договор № 45"}, {"text/rtf", "{\\rtf1 45}"}}));

    before = QDateTime::currentMSecsSinceEpoch();
    const Offering picture({"--png", "300x200"});
    const Entry second = isNewest(EntryType::Image, before);
    REQUIRE(second.formats.size() == 1);
    CHECK(second.formats.first().name == "image/png");
    CHECK(QImage::fromData(second.formats.first().data).size() == QSize(300, 200));

    before = QDateTime::currentMSecsSinceEpoch();
    const Offering files({"--files", "file:///etc/hostname", "file:///invented/Отчёт.pdf"});
    const Entry third = isNewest(EntryType::Files, before);
    REQUIRE(third.files.size() == 2);
    CHECK(third.files[0].uri == "file:///etc/hostname");
    CHECK(third.files[0].size.has_value());
    CHECK(third.files[1].uri == "file:///invented/Отчёт.pdf");
    CHECK(clip.problems.isEmpty());
}

TEST_CASE("Marks and limits hold on GNOME")
{
    const GnomeShell shell;
    GnomeRecording clip(shell);
    {
        Offering secret({"--text", "secret 5d1c", "--mark", "secret"});
        clip.wait(1);
        CHECK(clip.results.last() == ReadingResult::KeptOut);
        CHECK(shell.requests() == QByteArrayList{"x-kde-passwordManagerHint"});
        checkNotRequested(shell, secret, textName.toUtf8());

        const Offering large({"--png", "10x10", "--size", "65"});
        clip.wait(2);
        CHECK(clip.problems == QList<ProblemKind>{ProblemKind::TooLarge});
        const Offering silent({"--silent", textName});
        REQUIRE(eventually([&] { return clip.results.size() == 3; }, 12'000));
        CHECK(clip.problems == QList<ProblemKind>{ProblemKind::TooLarge, ProblemKind::NoAnswer});
        const Offering ordinary({"--text", "ordinary"});
        REQUIRE(eventually([&] { return clip.titles().value(0) == u"ordinary"; }));
    }
    CHECK(clip.titles() == QStringList{"ordinary"});
    CHECK(clip.recording->report().tooLarge == 1);
    CHECK(clip.recording->report().noAnswer == 1);
    checkInNoFile(clip.file.folder(), "secret 5d1c");
}

TEST_CASE("Large picture on GNOME")
{
    const GnomeShell shell;
    const GnomeRecording clip(shell);
    QElapsedTimer clock;
    clock.start();
    const Offering offer({"--png", "10x10", "--size", "63"});
    REQUIRE(eventually([&] { return !shell.requests().isEmpty(); }));
    const qint64 asked = clock.elapsed();
    REQUIRE(eventually([&] { return !clip.results.isEmpty(); }, 12'000));
    const qint64 read = clock.elapsed() - asked;
    REQUIRE(eventually([&] { return !clip.listed().isEmpty(); }, 12'000));
    WARN("63 MB: read in " << read << " ms, in the history after " << clock.elapsed() << " ms");
    const QByteArray data = clip.newest().formats.value(0).data;
    CHECK(data.size() == 63 * 1024 * 1024);
    CHECK((data == data.left(1'000).leftJustified(data.size(), ' ')));
    CHECK(QImage::fromData(data).size() == QSize(10, 10));
}

TEST_CASE("Pause and own copies on GNOME")
{
    const GnomeShell shell;
    GnomeRecording clip(shell);
    clip.recording->setPaused(true);
    QTest::qWait(200);
    Offering paused({"--text", "in the pause"});
    QTest::qWait(500);
    clip.recording->setPaused(false);
    QTest::qWait(500);
    checkNotRequested(shell, paused, textName.toUtf8());
    // What Clip's window puts on the clipboard has this mark; the window itself is checked in the real session.
    Offering own({"--text", "own", "--format", "application/x-clip-entry=1"});
    clip.wait(1);
    CHECK(clip.results.last() == ReadingResult::NotACopy);
    checkNotRequested(shell, own, textName.toUtf8());
    CHECK(shell.requests().isEmpty());
    CHECK(clip.listed().isEmpty());
}

TEST_CASE("Copies in a pause that a slow program outlasts")
{
    const GnomeShell shell;
    GnomeRecording clip(shell);
    Offering slow({"--html", "x", "--drip"});
    REQUIRE(eventually([&] { return shell.requests().contains("text/html"); }));
    clip.recording->setPaused(true);
    const Offering first({"--text", "first in the pause"}); // reported, but not answered before the reading ends
    QTest::qWait(200);
    const Offering second({"--text", "second in the pause"}); // so the extension keeps this one
    QTest::qWait(200);
    CHECK(clip.results.isEmpty()); // the slow one is still being read
    clip.recording->setPaused(false);
    REQUIRE(eventually([&] { return !clip.results.isEmpty(); }, 15'000));
    QTest::qWait(500);
    CHECK(shell.requests() == QByteArrayList{"text/html"});
    CHECK(clip.listed().isEmpty());
    const Offering next({"--text", "after the pause"});
    CHECK(eventually([&] { return clip.titles() == QStringList{"after the pause"}; }));
}

TEST_CASE("Copies on GNOME while Clip is gone")
{
    const GnomeShell shell;
    RunningClip clip(RunningClip::Real, {"XDG_RUNTIME_DIR=" + shell.runtime()});
    REQUIRE(clip.records("before"));
    const qint64 recorder = clip.recorders().value(0);
    killProcess(recorder, SIGSTOP); // else it starts clip again before the three have been made
    killProcess(clip.clips().value(0));
    killProcess(recorder, SIGCONT);
    QList<qint64> times;
    std::vector<std::unique_ptr<Offering>> offers;
    for (const char* text : {"one", "two", "three"}) {
        times << QDateTime::currentMSecsSinceEpoch();
        offers.push_back(std::make_unique<Offering>(QStringList{"--text", text}));
        QTest::qWait(1'000);
    }
    CHECK(clip.has({"three", "two", "one", "before"}, 10'000));
    CHECK(clip.clips().size() == 1);
    CHECK(clip.recorders() == QList<qint64>{recorder});
    Database db(clip.history(), SQLITE_OPEN_READWRITE);
    Statement rows = db.prepare("SELECT last_copied_at FROM entry WHERE title <> 'before' ORDER BY position");
    for (const qint64 time : times) {
        REQUIRE(rows.step());
        CHECK(rows.integer(0) >= time);
        CHECK(rows.integer(0) < time + 1'000);
    }
}

TEST_CASE("Source is the active program")
{
    const GnomeShell shell;
    const GnomeRecording clip(shell);
    {
        const GnomeWindow window(shell, editor);
        const Offering offer({"--text", "from the editor"});
        REQUIRE(eventually([&] { return clip.titles().value(0) == u"from the editor"; }));
        CHECK((clip.newest().summary.program == Program{editor, "Invented Editor"}));
        const GnomeWindow unknown(shell, "org.example.Unknown"); // has no desktop entry
        const Offering other({"--text", "from another"});
        REQUIRE(eventually([&] { return clip.titles().value(0) == u"from another"; }));
        CHECK((clip.newest().summary.program == Program{"org.example.Unknown", "org.example.Unknown"}));
    }
    REQUIRE(eventually([&] { return shell.ask("Active").value(0).toString().isEmpty(); }));
    const Offering offer({"--text", "from nowhere"});
    REQUIRE(eventually([&] { return clip.titles().value(0) == u"from nowhere"; }));
    CHECK_FALSE(clip.newest().summary.program);
    checkInNoFile(clip.file.folder(), GnomeWindow::title);
}

TEST_CASE("Source of a screenshot is unknown")
{
    const GnomeShell shell;
    const GnomeRecording clip(shell);
    const GnomeWindow window(shell, editor);
    QByteArray picture;
    QBuffer buffer(&picture);
    QImage image(20, 10, QImage::Format_RGB32);
    image.fill(Qt::red);
    REQUIRE(image.save(&buffer, "PNG"));
    shell.ask("SetPicture", {picture});
    REQUIRE(eventually([&] { return clip.listed().size() == 1; }));
    CHECK(clip.newest().formats.value(0).data == picture);
    CHECK_FALSE(clip.newest().summary.program);
}

TEST_CASE("Programs active just before the copy")
{
    const GnomeShell shell;
    REQUIRE(QDir(shell.runtime()).mkdir("clip"));
    recorder::ExtensionSource source({}, shell.bus());
    std::vector<recorder::Change> changes;
    source.setListener([&](const recorder::Change& change) { changes.push_back(change); });
    REQUIRE(eventually([&] { return source.state().state == RecorderState::Recording; }));
    const QStringList programs{editor, "org.example.One", "org.example.Two"};
    const GnomeWindow first(shell, programs[0]), second(shell, programs[1]), third(shell, programs[2]);
    // A window of X11 on the clipboard's side, so that nothing has to start at the moment of the copy.
    Offering offer({"--window", "org.example.Copier", "--text", "text", "--on-key"});
    const auto copyAfter = [&](int ms) {
        shell.activate(programs[0]);
        QTest::qWait(800);
        const auto before = changes.size();
        shell.ask("ActivateInTurn", {QStringList{programs[1], programs[2]}, 60});
        REQUIRE(eventually([&] { return shell.ask("Active").value(0).toString() == programs[2]; }));
        QTest::qWait(ms);
        offer.copy();
        REQUIRE(eventually([&] { return changes.size() == before + 1; }));
        CHECK((changes.back().program == Program{programs[2], programs[2]}));
        changes.back().possible.removeIf([](const QString& name) { return name.startsWith("gjs"); }); // what the processes run
        changes.back().possible.sort();
        return changes.back().possible;
    };
    CHECK(copyAfter(0) == programs);
    CHECK(copyAfter(800) == QStringList{programs[2]});
}

TEST_CASE("Recorder ends during a transfer")
{
    const GnomeShell shell;
    GnomeRecording clip(shell);
    const Offering dripping({"--html", "x", "--drip"});
    REQUIRE(eventually([&] { return shell.requests().contains("text/html"); }));
    QTest::qWait(300);
    clip.isReady = false;
    killProcess(clip.recording->recorderPid());
    CHECK(eventually([&] { return clip.isReady; }, 3'000));
    const Offering next({"--text", "next"});
    CHECK(eventually([&] { return clip.titles().value(0) == u"next"; }));
}

TEST_CASE("Nothing about copies on the session bus")
{
    const GnomeShell shell;
    const GnomeWindow window(shell, "org.example.Unique8c2e");
    const GnomeRecording clip(shell);
    QProcess monitor;
    monitor.start("dbus-monitor", {"--session"});
    REQUIRE(eventually([&] { return monitor.bytesAvailable() > 0; }));
    const Offering offer({"--text", "Unique text 41b7", "--html", "Unique text 41b7", "--format", "a/unique-format-93d0=x"});
    REQUIRE(eventually([&] { return clip.titles().value(0) == u"Unique text 41b7"; }));
    CHECK((clip.newest().summary.program == Program{"org.example.Unique8c2e", "org.example.Unique8c2e"}));
    shell.ask("Active"); // the monitor sees it
    QByteArray messages;
    CHECK(eventually([&] { return (messages += monitor.readAll()).contains("member=Active"); }));
    for (const char* secret : {"Unique text 41b7", "unique-format-93d0", GnomeWindow::title})
        CHECK_FALSE(messages.contains(secret));
    CHECK(messages.count("org.example.Unique8c2e") <= 1); // the answer to this test
    monitor.kill();
    monitor.waitForFinished();
}

// From here on: what GNOME offers again after a program has closed. It has read one format itself before.

namespace {

const QByteArray password = "Password 5d1c";
const QByteArray passwordMark = "x-kde-passwordManagerHint";
const QStringList secretOffer{"--text", password, "--mark", "secret"};

void waitForCopyOfTheShell(Offering& offer)
{
    REQUIRE(eventually([&] { return offer.requests().contains(textName.toUtf8()); }));
    QTest::qWait(200);
}

void closeAndWait(Offering& offer)
{
    offer.close();
    QTest::qWait(1'000);
}

// Whatever was tried, the password is nowhere.
void checkNoPassword(const GnomeShell& shell, const GnomeRecording& clip)
{
    for (const QByteArray& name : shell.requests())
        CHECK(name == passwordMark);
    CHECK(clip.listed().isEmpty());
    checkInNoFile(shell.home(), password);
    checkInNoFile(clip.file.folder(), password);
}

} // namespace

TEST_CASE("Password after its program closed")
{
    const GnomeShell shell;
    GnomeRecording clip(shell);
    Offering offer(secretOffer);
    clip.wait(1);
    waitForCopyOfTheShell(offer);
    closeAndWait(offer);
    checkNoPassword(shell, clip);
    CHECK(shell.requests().size() == 1);
}

TEST_CASE("Text after its program closed")
{
    const GnomeShell shell;
    GnomeRecording clip(shell);
    Offering offer({"--text", "ordinary"});
    clip.wait(1);
    const qint64 time = clip.newest().summary.lastCopiedMs;
    waitForCopyOfTheShell(offer);
    closeAndWait(offer);
    CHECK(clip.titles() == QStringList{"ordinary"});
    CHECK(clip.newest().summary.lastCopiedMs == time);
    CHECK(shell.requests() == QByteArrayList{textName.toUtf8()});
}

TEST_CASE("Text closed before it could be read")
{
    const GnomeShell shell;
    GnomeRecording clip(shell);
    const qint64 recorder = clip.recording->recorderPid();
    killProcess(recorder, SIGSTOP); // it gets the reports later
    Offering offer({"--text", "ordinary"});
    waitForCopyOfTheShell(offer);
    closeAndWait(offer);
    killProcess(recorder, SIGCONT);
    REQUIRE(eventually([&] { return !clip.listed().isEmpty(); }));
    QTest::qWait(300);
    CHECK(clip.titles() == QStringList{"ordinary"});
    CHECK(clip.copies.size() == 1);
}

TEST_CASE("Copy from an excluded program on GNOME")
{
    const GnomeShell shell;
    GnomeRecording clip(shell, {editor.toUpper()});
    {
        const GnomeWindow window(shell, editor);
        Offering offer({"--text", "hunter2"});
        clip.wait(1);
        CHECK(clip.results == QList<ReadingResult>{ReadingResult::KeptOut});
        waitForCopyOfTheShell(offer);
        closeAndWait(offer);
    }
    CHECK(shell.requests().isEmpty());
    CHECK(clip.titles().isEmpty());
    checkInNoFile(shell.runtime(), "hunter2");
    REQUIRE(eventually([&] { return shell.ask("Active").value(0).toString().isEmpty(); }));
    QTest::qWait(700);

    // The Shell puts back only the last content, so what could not be read may still be taken from it.
    const qint64 recorder = clip.recording->recorderPid();
    killProcess(recorder, SIGSTOP);
    Offering offer({"--text", "ordinary"});
    waitForCopyOfTheShell(offer);
    closeAndWait(offer);
    killProcess(recorder, SIGCONT);
    CHECK(eventually([&] { return clip.titles() == QStringList{"ordinary"}; }));
    {
        const Offering silent({"--text", "silent", "--silent", textName});
        QTest::qWait(500);
    }
    QTest::qWait(1'000);
    CHECK(clip.titles() == QStringList{"ordinary"});
    CHECK_FALSE(clip.copies.isEmpty());
    for (const NewEntry& copy : std::as_const(clip.copies))
        CHECK(copy.formats.value(0).data == "ordinary");
}

TEST_CASE("Window that is named after its title on GNOME")
{
    const GnomeShell shell;
    GnomeRecording clip(shell, {"keepass"});
    const MonoProgram mono;
    const QString title = "Edit Entry"; // of KeePass's window for an entry
    Offering offer(mono.options(titledWindow(title, "hunter2")), mono.path());
    shell.activate(title);
    QTest::qWait(700);
    offer.copy();
    clip.wait(1);
    CHECK(clip.results == QList<ReadingResult>{ReadingResult::KeptOut});
    CHECK(shell.requests().isEmpty());
    CHECK(clip.titles().isEmpty());
    checkInNoFile(shell.runtime(), "hunter2");
}

TEST_CASE("Excluded copy stays out after a restart on GNOME")
{
    const GnomeShell shell;
    GnomeRecording clip(shell, {editor});
    {
        const GnomeWindow window(shell, editor);
        const Offering offer({"--text", "hunter2"});
        clip.wait(1);
        REQUIRE(clip.results == QList<ReadingResult>{ReadingResult::KeptOut});
        clip.stop();
        clip.start();
        QTest::qWait(700);
        CHECK(shell.requests().isEmpty());
        CHECK(clip.titles().isEmpty());
    }
    REQUIRE(eventually([&] { return shell.ask("Active").value(0).toString().isEmpty(); }));
    QTest::qWait(700);
    const Offering next({"--text", "next"});
    CHECK(eventually([&] { return clip.titles() == QStringList{"next"}; }));
}

TEST_CASE("Program closes during a transfer")
{
    const GnomeShell shell;
    GnomeRecording clip(shell);
    Offering offer({"--text", "unused", "--drip"});
    REQUIRE(eventually([&] { return !shell.requests().isEmpty(); }));
    QTest::qWait(1'700); // a few bytes have come
    offer.close();
    clip.wait(1);
    CHECK(clip.results.last() == ReadingResult::Failed);
    QTest::qWait(500);
    CHECK(clip.listed().isEmpty());
}

TEST_CASE("Copy and closing while the recorder is away")
{
    const GnomeShell shell;
    Offering offer({"--text", "ordinary"});
    waitForCopyOfTheShell(offer);
    closeAndWait(offer);
    const GnomeRecording clip(shell);
    QTest::qWait(500);
    CHECK(shell.requests().isEmpty());
    CHECK(clip.listed().isEmpty());
}

TEST_CASE("Recorder started between copy and closing")
{
    const GnomeShell shell;
    Offering offer(secretOffer);
    waitForCopyOfTheShell(offer);
    GnomeRecording clip(shell);
    clip.wait(1);
    closeAndWait(offer);
    checkNoPassword(shell, clip);
}

TEST_CASE("Closing after a pause")
{
    const GnomeShell shell;
    GnomeRecording clip(shell);
    clip.recording->setPaused(true);
    QTest::qWait(200);
    Offering offer({"--text", "in the pause"});
    waitForCopyOfTheShell(offer);
    clip.recording->setPaused(false);
    QTest::qWait(300);
    closeAndWait(offer);
    CHECK(shell.requests().isEmpty());
    CHECK(clip.listed().isEmpty());
}

TEST_CASE("Password after the lock screen")
{
    const GnomeShell shell;
    GnomeRecording clip(shell);
    Offering offer(secretOffer);
    clip.wait(1);
    waitForCopyOfTheShell(offer);
    shell.switchExtension(false);
    REQUIRE(eventually([&] { return clip.lastState.state == RecorderState::NotWorking; }));
    closeAndWait(offer);
    shell.switchExtension(true);
    REQUIRE(eventually([&] { return clip.lastState.state == RecorderState::Recording; }));
    QTest::qWait(1'000);
    checkNoPassword(shell, clip);
    CHECK(shell.requests().size() == 1);
    const Offering next({"--text", "ordinary"});
    CHECK(eventually([&] { return clip.titles() == QStringList{"ordinary"}; }));
}

// From here on: what the user learns when the extension does not work.

TEST_CASE("Extension is turned on from the window")
{
    const GnomeShell shell({"CLIP_SHELL_OFF=1"});
    const GnomeRecording clip(shell, app::Recording::State::NotWorking);
    CHECK(clip.label("recordingState") == u"Запись не работает: расширение выключено");
    auto* button = clip.window->findChild<QPushButton*>("extensionButton");
    REQUIRE(button->isVisible());
    QTest::mouseClick(button, Qt::LeftButton);
    CHECK(eventually([&] { return clip.recording->state() == app::Recording::State::On; }));
    CHECK_FALSE(button->isVisible());
    const Offering offer({"--text", "after turning on"});
    CHECK(eventually([&] { return clip.titles() == QStringList{"after turning on"}; }));
}

TEST_CASE("GNOME version is not supported")
{
    const GnomeShell shell({"CLIP_SHELL_VERSIONS=50,51"});
    GnomeRecording clip(shell, app::Recording::State::NotWorking);
    CHECK(clip.label("recordingState") == u"Запись не работает: GNOME 48 не поддерживается");
    CHECK(clip.label("extension")
          == u"Clip пока не поддерживает GNOME 48. История сохранена. Запись, горячие клавиши и вставка заработают после обновления Clip.");
    clip.inStore([](HistoryStore& store) {
        REQUIRE(store.add(textCopy("Договор № 45")));
        REQUIRE(store.add(textCopy("other")));
    });
    auto* search = clip.window->findChild<QLineEdit*>("search");
    search->setText("договор");
    REQUIRE(eventually([&] { return clip.window->isUpToDate() && clip.window->findChild<app::EntryView*>("list")->model()->rowCount() == 1; }));
    QTest::keyClick(search, Qt::Key_Return);
    CHECK(eventually([&] { return QApplication::clipboard()->text() == u"Договор № 45"; }));
}

TEST_CASE("One notification per login")
{
    std::optional<GnomeShell> shell(std::in_place, QStringList{"CLIP_SHELL_OFF=1"});
    const auto environment = [&] { return QString("WAYLAND_DISPLAY=" + shell->runtime() + "/clip-shell"); };
    RunningClip clip(RunningClip::Real, {"CLIP_TEST_TIMES=hold=200,notification=1000", environment()});
    const auto told = [&] { // the Shell has notifications of its own
        return shell->ask("Notifications").value(0).toStringList().filter("Clip");
    };
    REQUIRE(eventually([&] { return !told().isEmpty(); }, 10'000));
    INFO(told().first().toStdString());
    CHECK(told().first().startsWith("Clip is not recording\nGNOME lets no ordinary program"));

    // Killed; the recorder starts it again.
    const qint64 first = clip.clips().value(0);
    killProcess(first);
    const bool isBack = eventually([&] { return clip.isRecording() && !clip.clips().contains(first); }, 15'000);
    INFO("clip: " << clip.clips().size() << ", clip-recorder: " << clip.recorders().size() << ", said: " << clip.errors().toStdString());
    REQUIRE(isBack);
    QTest::qWait(3'000);
    CHECK(told().size() == 1);

    // Another login, in which the runtime folder of Clip is still there.
    clip.end();
    shell.reset();
    shell.emplace(QStringList{"CLIP_SHELL_OFF=1"});
    clip.environment.insert("WAYLAND_DISPLAY", shell->runtime() + "/clip-shell");
    clip.environment.insert("DBUS_SESSION_BUS_ADDRESS", qEnvironmentVariable("DBUS_SESSION_BUS_ADDRESS"));
    clip.start();
    REQUIRE(eventually([&] { return !told().isEmpty(); }, 10'000));
    CHECK(shell->ask("Active").value(0).toString().isEmpty());
    shell->ask("ChooseNotification");
    CHECK(eventually([&] { return shell->ask("Active").value(0).toString() == u"org.clip.Clip"; }));
    QTest::qWait(2'000);
    CHECK(told().size() == 1);
}

TEST_CASE("Pause ends with the login on GNOME")
{
    std::optional<GnomeShell> shell(std::in_place);
    ClipRecording clip(ClipRecording::Later);
    const QByteArray runtime = qgetenv("XDG_RUNTIME_DIR");
    clip.settings.recorder = "/nonexistent";
    clip.settings.bus = shell->bus();
    clip.create();
    clip.recording->setPaused(true);
    clip.stop();
    clip.create();
    CHECK(clip.recording->isPaused()); // the same login
    clip.stop();
    shell.reset();
    shell.emplace();
    qputenv("XDG_RUNTIME_DIR", runtime);
    clip.settings.bus = shell->bus();
    clip.create();
    CHECK_FALSE(clip.recording->isPaused());
}
