#pragma once

#include "controls.hpp"
#include "excluded_programs.hpp"
#include "history_service.hpp"
#include "wording.hpp"

#include <QDialog>

class QLineEdit;
class QListWidget;
class QListWidgetItem;

namespace clip::app {

class ProgramIcons;

// Lets the user choose a program that is not excluded yet: first those that have entries, then the installed ones.
class ProgramDialog : public QDialog {
    Q_OBJECT
public:
    ProgramDialog(ProgramIcons& icons, HistoryService& service, const QList<Exclusion>& excluded, const Wording& wording, const Look& look,
                  QWidget* parent);

signals:
    void chosen(const clip::app::Exclusion& exclusion);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void readChoices();
    void showChoices();
    void choose();

    ProgramIcons& m_icons;
    const QList<Exclusion> m_excluded;
    const Wording m_wording;
    const Look m_look;
    std::optional<QList<Program>> m_ofHistory; // not known yet
    QList<Choice> m_choices;
    QLineEdit* m_search;
    QListWidget* m_list;
    Label* m_nothing;
    Button* m_choose;
};

} // namespace clip::app
