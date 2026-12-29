#pragma once

#include "controls.hpp"
#include "entry_list.hpp"
#include "retention.hpp"
#include "wording.hpp"

#include <QDateTime>

class QBoxLayout;
class QDialog;

namespace clip::app {

// Parts of the history that can be cleared.
enum class ClearChoice { LastHour, Today, OlderThan30Days, OlderThanYear, Dates };

// The entries that belong to it at this moment. The days are the user's local days, also those of 23 or 25 hours.
HistoryStore::Range rangeFor(ClearChoice choice, const QDateTime& now, QDate firstDay = {}, QDate lastDay = {});

// Of one copy, as the user reads it. The limit counts in 1024 x 1024 bytes, and nobody needs to know.
QString megabytes(const Wording& wording, qint64 bytes);

// How long and how much is kept, and how to get rid of it. It keeps nothing that has to outlast it.
class HistoryPage : public QWidget, public Themed {
    Q_OBJECT
public:
    HistoryPage(Retention& retention, const Wording& wording, const Clock& clock, const Look& look);

    void setLook(const Look& look) override { m_look = look; }

private:
    enum class Limit { Days, PictureDays, Entries, Bytes };

    void addRow(const Text* title, const Text* hint, Label* titleLabel, Label* hintLabel, Button* button);
    Label* addLine(const char* name, QColor Colours::* colour);
    Button* choiceButton(const char* name, const Text& title, Limit limit);
    QString shown(Limit limit, std::optional<qint64> value) const;
    void openChoices(Button* button, Limit limit);
    void choose(Limit limit, std::optional<qint64> value);
    void openCopySizes();
    void openClearing();
    void openDeletion();
    void show(); // the state as it is now
    QDialog* dialogWith(const char* name, QBoxLayout*& rows, const Text& title);
    // "Cancel", which has the focus, and the one that deletes.
    Button* addButtons(QDialog* dialog, QBoxLayout* rows, const Text& action);

    Retention& m_retention;
    const Wording m_wording;
    const Clock m_clock;
    Look m_look;
    QBoxLayout* m_rows;
    QList<std::pair<Button*, Limit>> m_choices;
    Button* m_maxCopy;
    Label* m_notSaved;
    Label* m_pinnedExceed;
    Label* m_size;
    Label* m_path;
    Label* m_waiting;
    Label* m_trouble; // of erasing
    Label* m_clearingFailed;
    Label* m_deletingFailed;
    Label* m_overwriting;
    Label* m_overwritingFailed;
    Button* m_clear;
    Button* m_deleteAll;
};

} // namespace clip::app
