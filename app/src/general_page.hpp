#pragma once

#include "autostart.hpp"
#include "controls.hpp"
#include "hotkeys.hpp"
#include "paste_desktop.hpp"
#include "recording.hpp"
#include "settings.hpp"
#include "wording.hpp"

class QBoxLayout;

namespace clip::app {

// For the user: "KDE Plasma, Wayland". The first value is that of XDG_CURRENT_DESKTOP.
QString desktopName(const QByteArray& current, bool isWayland);

// Start, icon, what choosing an entry does, and what works on this computer. Nothing in it has to outlast it.
class GeneralPage : public QWidget, public Themed {
    Q_OBJECT
public:
    struct Sources {
        Settings& settings;
        const Autostart& autostart;
        Hotkeys& hotkeys;
        Recording* recording; // without one, only `clip-sample` does that, it counts as on
        const PasteDesktop& paste;
        bool isGnome;
        bool isPlasmaWayland; // there Clip can paste, unless it was built for another Qt
        QString desktop;
    };
    GeneralPage(const Sources& sources, const Wording& wording, const Look& look);

    void setLook(const Look& look) override { m_look = look; }

protected:
    bool event(QEvent* event) override;

private:
    void addHeading(const Text& words, double size, QFont::Weight weight, QColor Colours::* colour);
    // The hint is made in any case.
    Label* addRow(const Text& title, const char* hintName, QWidget* control);
    Label* addLine(const char* name);
    Switch* makeSwitch(const char* name, const Text& title);
    void addFacts();
    void change(const std::function<void(General&)>& how);
    void switchAutostart(bool on);
    void openChoices();
    void show(); // the state as it is now
    QString waysWithoutIcon() const;
    enum class Extension { NotNeeded, Works, Missing, OwnCopy, AfterLogin, AfterUpdate };
    Extension extension() const; // GNOME's, which holds the hotkeys and pastes; Works: nothing is known against it
    QString recordingFact() const;
    QString hotkeysFact() const;
    QString pasteFact() const;

    const Sources m_sources;
    const Wording m_wording;
    Look m_look;
    QBoxLayout* m_rows;
    Label* m_notSaved;
    Switch* m_autostart;
    Label* m_autostartHint;
    Label* m_autostartFailed;
    std::optional<QString> m_failure; // of the last change of the autostart
    Switch* m_trayIcon;
    Label* m_ways;
    Button* m_choice;
    Label* m_choiceHint;
    Switch* m_formatting;
    Label* m_recordingFact;
    Label* m_hotkeysFact;
    Label* m_pasteFact;
};

} // namespace clip::app
