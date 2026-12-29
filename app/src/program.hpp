#pragma once

#include "help_window.hpp"
#include "hotkeys.hpp"
#include "latin_keys.hpp"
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
#include "take_over.hpp"
#include "tray.hpp"

#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QTranslator>

#include <functional>
#include <memory>
#include <optional>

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
            const QString& settingsPath = defaultSettingsPath(), std::optional<int> heldRecorder = {});
    ~ClipApp() override;

    enum class Show { Window, Quick, PastePlain, Settings, Nothing };
    Start start(Show show = Show::Window);
    MainWindow& window() { return *m_window; }
    HistoryService& service() { return *m_service; }
    Recording& recording() { return *m_recording; }
    Retention& retention() { return *m_retention; } // while it runs
    SettingsWindow* settingsWindow() const { return m_settingsWindow; }
    HelpWindow* helpWindow() const { return m_helpWindow; }

    // Whether the user is doing something with Clip, or Clip something for the user, that another version could not go on
    // with. A new window or dialog belongs here too.
    bool isInUse() const;
    // After finished(): the version that has been installed meanwhile takes the place of this one.
    bool isTakingOver() const { return m_isTakingOver; }
    Show next() const { return m_next; } // what the user has wanted since
    const ProgramFiles& files() const { return m_files; }
    void endNow(); // with the session

    // Closes the window, saves the waiting copies and ends both programs; then comes finished().
    void quit();

    // Called by a further start.
    void activate(const QString& token);
    void openSettings(const QString& token = {}, std::optional<SettingsPage> page = {}); // else the one that it shows
    void openHelp(const QString& part = {}); // else the one that it shows, or the first
    // Opens the small window, or closes it if it is open.
    void toggleQuick(const QString& token = {});
    void pastePlain(); // what is on the clipboard; on GNOME it only tells that this cannot be done
    void endPaste(); // before Clip ends

signals:
    void finished();

private:
    void watchForUpdate();
    void windowClosed(); // one of them
    bool isForNext(Show show); // it opens there, because this Clip is just ending
    void openFirst(Show show);
    void openNow();
    Show dropFirst(); // what was waited with
    void openFromTray();
    void applyGeneral(); // the settings of that page
    void applyAppearance();
    HelpFacts helpFacts() const;
    void updateHelp(); // if something has changed of what it says
    void speak(Language language);
    void makeQuick(); // the small window, and everything that is connected to it
    void renewQuick(); // if it was made for other settings and has nothing to do
    void sendRules(); // to the recording
    void showInFront(QWidget& window); // one that Clip has opened itself
    static void bringForward(QWidget& window); // after a click on the tray icon
    void hotkeyPressed(Function function);
    void turnPause();
    bool bringOnGnome(QWidget& window, bool isCentred); // false if there is no extension that could
    bool isWindowVisible() const; // one of them

    ProgramFiles m_files; // first, to notice an update from the beginning
    const bool m_areFilesRefused;
    AppearanceSource m_scheme; // follows the desktop
    const Language m_systemLanguage;
    Wording m_wording; // all windows share its language
    QTranslator m_ofQt; // for what Qt itself says
    PlasmaWindows m_plasmaWindows;
    std::unique_ptr<GnomeDesktop> m_gnome; // only there, on Wayland
    std::unique_ptr<PasteDesktop> m_pasteDesktop;
    std::unique_ptr<ReaderLookup> m_readers; // only on Wayland
    std::unique_ptr<Paste> m_paste; // the windows use it
    std::unique_ptr<HistoryService> m_service;
    std::unique_ptr<MainWindow> m_window;
    LatinKeys m_latinKeys; // after the main window, which looks for held keys
    struct MadeFor {
        Language language = Language::Russian;
        int entries = 0;
        bool hasRowDetails = true;
        bool operator==(const MadeFor&) const = default;
    };
    MadeFor quickSettings() const;
    MadeFor m_quickMadeFor;
    std::unique_ptr<QuickWindow> m_quick; // uses parts of the other one. Nobody else keeps a pointer to it
    std::unique_ptr<Recording> m_recording;
    std::unique_ptr<PlainPaste> m_plain; // not on GNOME
    CopyNotification m_refusal; // there
    CopyNotification m_pauseNotice;
    const QString m_settingsPath;
    std::unique_ptr<Settings> m_settings; // these two while it runs
    std::unique_ptr<Retention> m_retention;
    const Autostart m_autostart = Autostart::ofSession();
    QPointer<SettingsWindow> m_settingsWindow;
    QPointer<HelpWindow> m_helpWindow;
    std::unique_ptr<Tray> m_tray; // while it runs
    std::unique_ptr<TroubleNotification> m_notification;
    std::unique_ptr<Hotkeys> m_hotkeys;
    std::unique_ptr<TakeOver> m_takeOver; // while it runs
    bool m_isTakingOver = false;
    Show m_next = Show::Nothing;
    Show m_first = Show::Nothing; // waits for the extension
    QTimer m_firstWait;
    bool m_isRunning = false;
    bool m_isRefusalNoted = false; // in the error output
};

// The whole program; returns its exit code. If another version has been installed meanwhile, that one goes on in this process.
int runClip(int argc, char** argv, const std::function<void(ClipApp&)>& started = {});

} // namespace clip::app
