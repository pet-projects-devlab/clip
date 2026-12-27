#pragma once

#include "main_window.hpp"
#include "recording.hpp"

#include <QObject>

#include <functional>
#include <memory>

namespace clip::app {

// The one Clip of a user's session: the history, its window and the name on the session bus. Needs a QApplication.
class ClipApp : public QObject {
    Q_OBJECT
public:
    enum class Start {
        Running,    // the window opens
        HandedOver, // another Clip runs and has been asked to show its window
        NoBus,
        NoAnswer // another Clip runs, but it does not react
    };

    ClipApp(const QString& historyPath, Language language);
    ~ClipApp() override;

    Start start();
    MainWindow& window() { return *m_window; }
    HistoryService& service() { return *m_service; }

    // Called by a further start.
    void activate(const QString& token);

signals:
    // The window is closed and nobody needs this program any more.
    void finished();

private:
    void endIfUnused();

    SchemeSource m_scheme; // follows the desktop
    std::unique_ptr<HistoryService> m_service;
    std::unique_ptr<MainWindow> m_window;
    std::unique_ptr<Recording> m_recording;
    bool m_isRunning = false;
};

// Runs the program inside the QApplication and returns its exit code.
int runClip(const std::function<void(ClipApp&)>& started = {});

} // namespace clip::app
