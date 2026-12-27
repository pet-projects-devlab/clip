#include "helpers.hpp"
#include "program.hpp"
#include "window_fixture.hpp"

#include <QDBusConnection>
#include <QMenu>

#include <csignal>

using namespace clip;
using namespace clip::app;
using namespace clip::handover;
using namespace clip::test;

namespace {

// The window with its recording; the test plays the recorder.
class RecordingWindow : public WindowTest {
public:
    explicit RecordingWindow(const QString& program = QStringLiteral("/nonexistent"))
    {
        qputenv("XDG_RUNTIME_DIR", m_runtime.path().toUtf8());
        settings.recorder = program;
        settings.adoptMs = 60'000;
        settings.saveAgainMs = 100;
        beforeOpening = [this](HistoryService& service) {
            recording = std::make_unique<Recording>(service, [this] { return window->isVisible() && !window->isMinimized(); }, settings);
            window->attach(*recording);
            recording->start();
        };
    }
    void connectRecorder(RecorderState state = RecorderState::Recording)
    {
        auto* socket = new QLocalSocket;
        socket->connectToServer(socketPath());
        REQUIRE(socket->waitForConnected());
        recorder = std::make_unique<Connection>(socket);
        QObject::connect(recorder.get(), &Connection::received, recorder.get(), [this](const Message& message) { received << message; });
        recorder->send(Hello{protocolVersion, 4'000'000});
        recorder->send(State{state, {}});
        REQUIRE(eventually([&] { return !received.isEmpty(); }));
    }
    void copy(const QString& text) { recorder->send(Copy{++m_number, false, textCopy(text, QDateTime::currentMSecsSinceEpoch())}); }
    [[nodiscard]] bool says(const QString& state) { return eventually([&] { return label("recordingState") == state; }); }
    QString buttonName() const { return child("pauseRecording")->accessibleName(); }

    Recording::Settings settings;
    std::unique_ptr<Recording> recording;
    std::unique_ptr<Connection> recorder;
    QList<Message> received;

private:
    QTemporaryDir m_runtime;
    quint64 m_number = 0;
};

} // namespace

TEST_CASE("Pausing and resuming in the window")
{
    RecordingWindow test;
    test.open();
    test.connectRecorder();
    CHECK(test.says("Запись включена"));
    CHECK(test.buttonName() == u"Приостановить запись");
    test.received.clear();

    test.click("pauseRecording");
    CHECK(test.says("Запись приостановлена"));
    CHECK(test.buttonName() == u"Возобновить запись");
    CHECK(eventually([&] { return test.received == QList<Message>{Pause{true}}; }));

    // The next control after the search field.
    test.search()->setFocus();
    test.press(Qt::Key_Tab);
    REQUIRE(QApplication::focusWidget() == test.child("pauseRecording"));
    test.press(Qt::Key_Space);
    CHECK(test.says("Запись включена"));
    CHECK(test.buttonName() == u"Приостановить запись");
    CHECK(eventually([&] { return test.received == QList<Message>{Pause{true}, Pause{false}}; }));
}

TEST_CASE("Recording trouble is shown")
{
    RecordingWindow test;
    SECTION("the copies cannot be saved")
    {
        test.open();
        test.connectRecorder();
        for (const auto& [error, words] : {std::pair(StoreError::DiskFull, "на диске нет места"),
                                           std::pair(StoreError::Busy, "история занята другой программой"),
                                           std::pair(StoreError::NoAccess, "нет доступа к файлу истории")}) {
            INFO(words);
            REQUIRE(test.settled());
            test.service->failNext(error, 100);
            test.copy(QString::fromUtf8(words));
            CHECK(test.says("Запись не работает: " + QString::fromUtf8(words)));
            test.service->failNext(error, 0);
            CHECK(test.says("Запись включена"));
        }
    }
    SECTION("the recorder does not start")
    {
        test.settings.adoptMs = 0;
        test.open();
        CHECK(test.says("Запись не работает: программа записи не запускается"));
        CHECK(test.child("recorderGone")->isVisible());
        test.connectRecorder();
        CHECK(test.says("Запись включена"));
        CHECK_FALSE(test.child("recorderGone")->isVisible());
    }
    SECTION("the desktop is not supported")
    {
        const bool isGnome = GENERATE(false, true);
        qputenv("XDG_CURRENT_DESKTOP", isGnome ? "ubuntu:GNOME" : "sway");
        test.open();
        test.connectRecorder(RecorderState::Unsupported);
        test.recorder->send(Goodbye{});
        test.recorder->close();
        CHECK(test.says(isGnome ? "Запись на GNOME пока не поддерживается" : "Запись на этом рабочем столе не поддерживается"));
        CHECK_FALSE(test.child("pauseRecording")->isEnabled());
        QTest::qWait(300);
        CHECK(test.label("recordingState").contains("не поддерживается"));
        qunsetenv("XDG_CURRENT_DESKTOP");
    }
}

TEST_CASE("Unrecorded copies are reported")
{
    RecordingWindow test;
    test.open();
    test.connectRecorder();
    test.window->close();
    test.recorder->send(Problem{ProblemKind::TooLarge, 1});
    test.recorder->send(Problem{ProblemKind::NoAnswer, 1});
    test.recorder->send(Problem{ProblemKind::TooLarge, 1});
    REQUIRE(eventually([&] { return test.recording->report().tooLarge == 2; }));
    test.window->showFresh();
    CHECK(test.label("unrecorded") == u"Не записано копий: 3 (слишком большие: 2; программа не ответила: 1).");
    REQUIRE(test.child("unrecorded")->isVisible());
    CHECK_FALSE(test.child("copiedTooOften")->isVisible());

    REQUIRE(test.settled());
    QTest::qWait(100); // the notice has its place
    test.click("unrecordedDismiss");
    CHECK_FALSE(test.child("unrecorded")->isVisible());
    // The next message does not count the old ones again.
    test.recorder->send(Problem{ProblemKind::FormattingLeftOut, 1});
    test.recorder->send(Problem{ProblemKind::Loop, 1});
    CHECK(eventually([&] { return test.child("unrecorded")->isVisible() && test.child("copiedTooOften")->isVisible(); }));
    CHECK(test.label("unrecorded") == u"Без оформления записано: 1.");
    CHECK(test.label("copiedTooOften") == u"Одна из программ меняла буфер обмена слишком часто, записано только последнее");
}

TEST_CASE("Report of unrecorded copies in words")
{
    Recording::Report report;
    CHECK(reportText(report, Wording(Language::Russian)).isEmpty());
    report.tooLarge = 1;
    report.noAnswer = 2;
    report.lost = 3;
    report.notSaved = 4;
    report.withoutFormatting = 5;
    CHECK(reportText(report, Wording(Language::Russian)) ==
          u"Не записано копий: 10 (слишком большие: 1; программа не ответила: 2; не хватило памяти: 3; ошибка сохранения: 4). "
          u"Без оформления записано: 5.");
    CHECK(reportText(report, Wording(Language::English)) ==
          u"Copies not recorded: 10 (too large: 1; the program did not answer: 2; too many waiting: 3; saving failed: 4). "
          u"Recorded without formatting: 5.");
}

TEST_CASE("Quit from the menu")
{
    const QTemporaryDir runtime;
    qputenv("XDG_RUNTIME_DIR", runtime.path().toUtf8());
    const HistoryFile file;
    Recording::Settings settings;
    settings.recorder = QStringLiteral(CLIP_RECORDER);
    settings.adoptMs = 0;
    ClipApp program(file.path(), Language::Russian, settings);
    QSignalSpy finished(&program, &ClipApp::finished);
    REQUIRE(program.start() == ClipApp::Start::Running);
    MainWindow& window = program.window();
    REQUIRE(eventually([&] { return window.isUpToDate() && window.isActiveWindow() && program.recording().recorderPid() > 0; }, 10'000));
    const auto recorder = static_cast<pid_t>(program.recording().recorderPid());

    window.findChild<QLineEdit*>("search")->setFocus();
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Tab);
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Tab);
    REQUIRE(QApplication::focusWidget() == window.findChild<QPushButton*>("menu"));
    CHECK(QApplication::focusWidget()->accessibleName() == u"Меню");
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Space);
    REQUIRE(eventually([] { return QApplication::activePopupWidget() != nullptr; }));
    auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
    REQUIRE(menu);
    REQUIRE(menu->actions().size() == 1);
    CHECK(menu->actions().first()->text() == u"Завершить Clip");
    QTest::keyClick(menu, Qt::Key_Down);
    QTest::keyClick(menu, Qt::Key_Return);
    CHECK(eventually([&] { return finished.size() == 1; }));
    CHECK_FALSE(window.isVisible());
    CHECK(eventually([&] { return ::kill(recorder, 0) != 0; }));
}

TEST_CASE("Longest recording state in the smallest window")
{
    RecordingWindow test;
    test.language = GENERATE(Language::Russian, Language::English);
    prepare(test.file, [](HistoryStore& store) { REQUIRE(store.add(textCopy("a"))); });
    test.open();
    test.connectRecorder();
    test.service->failNext(StoreError::Busy, 100);
    test.copy("b");
    REQUIRE(eventually([&] { return test.recording->trouble().has_value(); }));
    test.window->resize(test.window->minimumSize());
    QTest::qWait(100);
    CHECK(test.window->size() == test.window->minimumSize());
    for (const char* name : {"recordingState", "status"}) {
        const auto* label = test.child<QLabel>(name);
        INFO(name << ": " << label->text().toStdString());
        CHECK(label->width() >= label->fontMetrics().horizontalAdvance(label->text()));
        CHECK(label->mapTo(test.window.get(), QPoint(label->width(), 0)).x() <= test.window->width());
    }
    for (const char* name : {"pauseRecording", "menu", "search"}) {
        const auto* widget = test.child(name);
        CHECK(widget->width() >= widget->minimumSizeHint().width());
        CHECK(widget->mapTo(test.window.get(), QPoint(widget->width(), 0)).x() <= test.window->width());
    }
}
