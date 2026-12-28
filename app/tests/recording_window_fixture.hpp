#pragma once

#include "window_fixture.hpp"

#include <QTemporaryDir>

namespace clip::test {

// The window with its recording; the test plays the recorder.
class RecordingWindow : public WindowTest {
public:
    explicit RecordingWindow(const QString& program = QStringLiteral("/nonexistent"))
    {
        qputenv("XDG_RUNTIME_DIR", m_runtime.path().toUtf8());
        settings.recorder = program;
        settings.adoptMs = 60'000;
        settings.saveAgainMs = 100;
        beforeOpening = [this](app::HistoryService& service) {
            recording = std::make_unique<app::Recording>(service, [this] { return isSomeWindowVisible(); }, settings);
            window->attach(*recording);
            QObject::connect(window.get(), &app::MainWindow::closed, recording.get(), &app::Recording::windowClosed, Qt::QueuedConnection);
            recording->start();
        };
    }
    void connectRecorder(handover::RecorderState state = handover::RecorderState::Recording)
    {
        auto* socket = new QLocalSocket;
        socket->connectToServer(handover::socketPath());
        REQUIRE(socket->waitForConnected());
        recorder = std::make_unique<handover::Connection>(socket);
        QObject::connect(recorder.get(), &handover::Connection::received, recorder.get(), [this](const handover::Message& message) { received << message; });
        recorder->send(handover::Hello{handover::protocolVersion, 4'000'000});
        recorder->send(handover::State{state, {}});
        REQUIRE(eventually([&] { return !received.isEmpty(); }));
    }
    virtual bool isSomeWindowVisible() const { return window->isVisible() && !window->isMinimized(); }
    void copy(const QString& text) { copy(textCopy(text, QDateTime::currentMSecsSinceEpoch())); }
    void copy(const NewEntry& entry) { recorder->send(handover::Copy{++m_number, false, entry}); }
    [[nodiscard]] bool says(const QString& state) { return eventually([&] { return label("recordingState") == state; }); }
    QString buttonName() const { return child("pauseRecording")->accessibleName(); }

    app::Recording::Settings settings;
    std::unique_ptr<app::Recording> recording;
    std::unique_ptr<handover::Connection> recorder;
    QList<handover::Message> received;

private:
    QTemporaryDir m_runtime;
    quint64 m_number = 0;
};

} // namespace clip::test
