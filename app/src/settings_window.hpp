#pragma once

#include "controls.hpp"
#include "entry_list.hpp"
#include "retention.hpp"
#include "wording.hpp"

#include <QWidget>

class QScrollArea;

namespace clip::app {

// The settings: a list of pages at the side, and one page. Every change works at once.
class SettingsWindow : public QWidget {
    Q_OBJECT
public:
    SettingsWindow(Retention& retention, SchemeSource& scheme, const Wording& wording, const Clock& clock);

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

    Retention& m_retention;
    SchemeSource& m_scheme;
    const Wording m_wording;
    const Clock m_clock;
    Look m_look;
    QWidget* m_contents = nullptr;
    QScrollArea* m_page = nullptr;
};

} // namespace clip::app
