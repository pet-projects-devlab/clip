#pragma once

#include "hotkeys.hpp"
#include "main_window.hpp"
#include "notification.hpp"
#include "paste.hpp"
#include "plasma_windows.hpp"
#include "quick_window.hpp"
#include "reader_lookup.hpp"
#include "recording.hpp"
#include "retention.hpp"
#include "settings.hpp"
#include "settings_window.hpp"
#include "tray.hpp"

#include <QObject>
#include <QPointer>

#include <functional>
#include <memory>

namespace clip::app {

class GnomeDesktop;
class PlainPaste;

// The one Clip of a user's session: the history, its window and the name on the session bus. Needs a QApplication.
class ClipApp : public QObject {
    Q_OBJECT
public:
    enum class Start {
        Running,
        HandedOver, // another Clip runs, and has been asked to show its window if this one was to show its own
        NoBus,
        NoAnswer // another Clip runs, but it does not react
    };

    ClipApp(const QString& historyPath, Language language, const Recording::Settings& settings = {},
            const QString& settingsPath = defaultSettingsPath());
    ~ClipApp() override;

    enum class Show { Window, Quick, PastePlain, Settings, Nothing };
    Start start(Show show = Show::Window);
    MainWindow& window() { return *m_window; }
    HistoryService& service() { return *m_service; }
    Recording& recording() { return *m_recording; }
    Retention& retention() { return *m_retention; } // while it runs
    SettingsWindow* settingsWindow() const { return m_settingsWindow; }

    // Closes the window, saves the waiting copies and ends both programs; then comes finished().
    void quit();

    // Called by a further start.
    void activate(const QString& token);
    void openSettings(const QString& token = {});
    // Opens the small window, or closes it if it is open.
    void toggleQuick(const QString& token = {});
    void pastePlain(); // what is on the clipboard; on GNOME it only tells that this cannot be done
    void endPaste(); // before Clip ends

signals:
    void finished();

private:
    void openFromTray();
    static void bringForward(QWidget& window); // after a click on the tray icon
    void hotkeyPressed(Function function);
    bool bringOnGnome(QWidget& window, bool isCentred); // false if there is no extension that could
    bool isWindowVisible() const; // one of them

    SchemeSource m_scheme; // follows the desktop
    PlasmaWindows m_plasmaWindows;
    std::unique_ptr<GnomeDesktop> m_gnome; // only there, on Wayland
    std::unique_ptr<PasteDesktop> m_pasteDesktop;
    std::unique_ptr<ReaderLookup> m_readers; // only on Wayland
    std::unique_ptr<Paste> m_paste; // the windows use it
    std::unique_ptr<HistoryService> m_service;
    std::unique_ptr<MainWindow> m_window;
    std::unique_ptr<QuickWindow> m_quick; // uses parts of the other one. Nobody else keeps a pointer to it
    std::unique_ptr<Recording> m_recording;
    std::unique_ptr<PlainPaste> m_plain; // not on GNOME
    CopyNotification m_refusal; // there
    const Wording m_wording;
    const QString m_settingsPath;
    std::unique_ptr<Settings> m_settings; // these two while it runs
    std::unique_ptr<Retention> m_retention;
    QPointer<SettingsWindow> m_settingsWindow;
    std::unique_ptr<Tray> m_tray; // while it runs
    std::unique_ptr<TroubleNotification> m_notification;
    std::unique_ptr<Hotkeys> m_hotkeys;
    bool m_isRunning = false;
    bool m_isRefusalNoted = false; // in the error output
};

// Runs the program inside the QApplication and returns its exit code.
int runClip(ClipApp::Show show, const std::function<void(ClipApp&)>& started = {});

} // namespace clip::app
