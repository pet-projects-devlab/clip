#pragma once

#include "controls.hpp"
#include "entry_list.hpp"
#include "general_page.hpp"
#include "hotkeys_page.hpp"
#include "privacy_page.hpp"
#include "retention.hpp"
#include "wording.hpp"

#include <QTimer>
#include <QWidget>

class QScrollArea;

namespace clip::app {

// The settings: a list of pages at the side, and one page. Every change works at once.
class SettingsWindow : public QWidget {
    Q_OBJECT
public:
    // What the sources name must live longer.
    SettingsWindow(const GeneralPage::Sources& sources, Retention& retention, ProgramIcons& icons, AppearanceSource& scheme, const Wording& wording,
                   const Clock& clock);
    ~SettingsWindow() override { delete m_contents; } // it says where the keyboard goes, and needs the states of the pages for it

    void showPage(SettingsPage page);

    // Everything in the window, once more. Only while no dialog is open.
    void build();

signals:
    void closed();
    void helpWanted(const QString& part); // the one that fits the page

protected:
    void showEvent(QShowEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    void updateLook();
    void buildSoon(); // once, however much changes until then
    void buildInPlace(); // what the user looks at stays
    void fillPage();

    const GeneralPage::Sources m_sources;
    Retention& m_retention;
    ProgramIcons& m_icons;
    AppearanceSource& m_scheme;
    const Wording m_wording;
    const Clock m_clock;
    Look m_look;
    QWidget* m_contents = nullptr;
    QScrollArea* m_page = nullptr;
    QList<std::pair<Button*, SettingsPage>> m_items; // in the list at the side
    SettingsPage m_shown = SettingsPage::General;
    PrivacyPageState m_privacy;
    HotkeysPageState m_hotkeys;
    TextSize m_builtFor{};
    QTimer m_build;
    int m_scrolled = 0; // when it was started
};

} // namespace clip::app
