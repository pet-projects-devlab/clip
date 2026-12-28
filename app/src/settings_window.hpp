#pragma once

#include "controls.hpp"
#include "entry_list.hpp"
#include "privacy_page.hpp"
#include "retention.hpp"
#include "wording.hpp"

#include <QWidget>

class QScrollArea;

namespace clip::app {

// The settings: a list of pages at the side, and one page. Every change works at once.
class SettingsWindow : public QWidget {
    Q_OBJECT
public:
    // Without a recording only in `clip-sample`.
    SettingsWindow(Retention& retention, Recording* recording, ProgramIcons& icons, SchemeSource& scheme, const Wording& wording,
                   const Clock& clock);

    void showPage(SettingsPage page);

    // Everything in the window, once more. Only while no dialog is open.
    void build();

signals:
    void closed();

protected:
    void showEvent(QShowEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    void updateLook();
    void fillPage();

    Retention& m_retention;
    Recording* const m_recording;
    ProgramIcons& m_icons;
    SchemeSource& m_scheme;
    const Wording m_wording;
    const Clock m_clock;
    Look m_look;
    QWidget* m_contents = nullptr;
    QScrollArea* m_page = nullptr;
    QList<std::pair<Button*, SettingsPage>> m_items; // in the list at the side
    SettingsPage m_shown = SettingsPage::History;
    PrivacyPageState m_privacy;
};

} // namespace clip::app
