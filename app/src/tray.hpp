#pragma once

#include "recording.hpp"
#include "wording.hpp"

#include <QIcon>
#include <QMenu>
#include <QSystemTrayIcon>

#include <memory>

class QDBusPendingCallWatcher;

namespace clip::app {

enum class TrayLook { Recording, Paused, Trouble };
QIcon trayIcon(TrayLook look);

// Clip's icon beside the clock, as soon as the desktop has a place for it. Without one nothing is said.
class Tray : public QObject {
    Q_OBJECT
public:
    Tray(Recording& recording, const Wording& wording, bool isWanted = true, QObject* parent = nullptr);

    void setWanted(bool isWanted); // by the user
    void hide(); // for good

signals:
    void openWanted();
    void settingsWanted();
    void quitWanted();

private slots:
    void lookForHost();

private:
    void create();
    void showState();

    Recording& m_recording;
    const Wording m_wording;
    bool m_isWanted;
    bool m_isOver = false;
    QMenu m_menu;
    QAction* m_state;
    QAction* m_open;
    QAction* m_package; // in the menu when another one is needed
    QAction* m_pause;
    std::optional<TrayLook> m_look;
    std::unique_ptr<QSystemTrayIcon> m_icon; // not before there is a tray: Qt looks for one only once
};

} // namespace clip::app
