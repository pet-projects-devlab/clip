#pragma once

#include "controls.hpp"
#include "retention.hpp"
#include "wording.hpp"

#include <QTimer>

class QBoxLayout;
class QDialog;

namespace clip::app {

class ProgramIcons;

// What the page offers until the settings window is closed. The page itself may be destroyed and built anew before that.
struct PrivacyPageState {
    struct Removed {
        Exclusion exclusion;
        qsizetype place = 0; // in the list
    };
    QList<Removed> removed; // can be put back
    bool isLimitsOpen = false;
};

// What is not recorded: excluded programs, a pause; and what this cannot do.
class PrivacyPage : public QWidget, public Themed {
    Q_OBJECT
public:
    // Without a recording, only `clip-sample` does that, there is no pause.
    PrivacyPage(PrivacyPageState& state, Retention& retention, Recording* recording, ProgramIcons& icons, const Wording& wording, const Look& look);

    void setLook(const Look& look) override { m_look = look; }

protected:
    void showEvent(QShowEvent* event) override;

private:
    struct Row {
        Exclusion exclusion;
        bool isRemoved = false;
        qint64 entries = 0; // without the pinned ones
        qint64 pinned = 0;
        QString iconId;
        bool operator==(const Row&) const = default;
    };
    struct Rows {
        QList<Row> list;
        QStringList others; // excluded, but neither installed nor in the history
        bool operator==(const Rows&) const = default;
    };

    void addHeading(const Text& words, double size, QFont::Weight weight, QColor Colours::* colour);
    void addLimits();
    void addPause();
    Rows rowsNow() const;
    void showRows();
    void arrangeFocus();
    QWidget* widgetOf(const Row& row);
    void showPause();
    void showNaming();
    void remove(const Exclusion& exclusion, qsizetype place);
    void putBack(const Exclusion& exclusion);
    void chooseProgram();
    void exclude(const Exclusion& exclusion);
    void askAboutEntries(const Exclusion& exclusion);
    void openQuestion(const Exclusion& exclusion, const QStringList& ids, qint64 entries, qint64 pinned);
    void wantCounts();
    void askCounts();
    void showTrouble(); // of deleting the entries of a program

    PrivacyPageState& m_state;
    Retention& m_retention;
    Recording* const m_recording;
    ProgramIcons& m_icons;
    const Wording m_wording;
    Look m_look;
    QBoxLayout* m_rows;
    QWidget* m_namelessBox = nullptr;
    Label* m_nameless = nullptr;
    Label* m_notSaved;
    QBoxLayout* m_programs;          // holds the next one
    QWidget* m_programList = nullptr; // with all rows
    Label* m_entriesFailed;
    std::optional<StoreError> m_countingTrouble; // when a program was excluded
    bool m_isDeleting = false; // from here, so its trouble belongs here too
    Button* m_add;
    Label* m_pauseState = nullptr;
    Button* m_resume = nullptr;
    Rows m_shown;
    QList<HistoryStore::ProgramCount> m_counts;
    QTimer m_nextCounts; // while it runs they have just been asked for
    bool m_areCountsWanted = false;
    qint64 m_countedTotal = -1;
    qint64 m_countedCopies = -1;
};

} // namespace clip::app
