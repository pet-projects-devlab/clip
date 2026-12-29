#pragma once

#include "choosing.hpp"
#include "controls.hpp"
#include "entry_delegate.hpp"
#include "entry_list.hpp"
#include "notification.hpp"
#include "paste.hpp"
#include "quick_place.hpp"
#include "row_contents.hpp"

#include <QTimer>
#include <QWidget>

#include <optional>
#include <set>

class QLineEdit;
class QScrollBar;
class QVBoxLayout;

namespace clip::app {

struct CopyOutcome;

// How many whole rows the small window shows on a screen of this height, if everything around the list is `others` high.
int visibleRows(int screenHeight, int rowHeight, int others);

// The small window for quick paste: a search field, the newest entries, and keys that choose one of them. It is made
// once and hidden; while it is hidden it keeps nothing of the history.
class QuickWindow : public QWidget {
    Q_OBJECT
public:
    struct Timings {
        int searchDelayMs = 150;
        int searchingNoticeMs = 300;
        int silentKeyMs = 2'000; // a key that is really held repeats
    };

    // It lists at most so many entries.
    QuickWindow(HistoryService& service, AppearanceSource& scheme, const Wording& wording, const Clock& clock, PictureReader& pictures,
                FileChecker& files, ProgramIcons& icons, int entries, const Timings& timings);

    // From now on a choice is pasted into the program that was active when the window opened. Both must live longer.
    void pasteWith(PasteDesktop& desktop, Paste& paste);
    void setChoosing(const Choosing& choosing); // else a choice is pasted with its formatting

    // Is called whenever the window opens, and tells whether somebody else gives it its place and the keyboard.
    void bringWith(std::function<bool()> bring) { m_bring = std::move(bring); }

    // Always begins anew, unless it is open already.
    void open();
    void toggle(); // what its hotkey does
    void dismiss(); // also while the desktop is still asked what lies below
    void setScreenSize(QSize size) { m_screenSize = size; } // for tests: of the screen on which it will open
    // From a choice until it is closed or has failed.
    bool isBusy() const { return m_isBusy; }
    // Open or opening, an entry is being copied, or its paste has not ended: also after the window has closed.
    bool isAtWork() const;
    // Whether the list belongs to what is in the search field.
    bool isUpToDate() const { return !m_isOutdated; }
    const RowContents& contents() const { return m_contents; }

public slots:
    void copySaved(); // a recorded one is in the history now

signals:
    void closed();
    void chosen(qint64 id, bool plain); // whether its formatting is left out
    void historyWanted(const QString& words); // the whole one, with this search. It is still open then

protected:
    bool event(QEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    // What a key does to the list. While the list is on its way, such keys wait for it.
    struct Action {
        enum Kind { Up, Down, PageUp, PageDown, ChooseSelected, ChooseByKey, CopySelected } kind;
        int key = 0; // the row in view that it stands for
        bool withShift = false;
    };

    void build();
    QWidget* buildBottom();
    void updateLook();
    void layOut();

    void openOver(const std::optional<Target>& target);
    void closeByItself();
    bool isListOnItsWay() const;
    bool handleKey(const QKeyEvent& event);
    static std::optional<Action> actionOf(const QKeyEvent& event);
    void act(const Action& action);
    void choose(int row, bool withShift) { choose(row, m_choosing.form(withShift), pastes()); }
    void choose(int row, Form form, bool isPasted);
    bool pastes() const { return m_choosing.pastes && m_target && m_target->canPaste; }
    void showKeys(); // what they do
    void copied(quint64 choice, const CopyOutcome& outcome);
    void closeIfDone();
    void closeForPaste();
    void pasteFinished(Outcome outcome);
    void pasteTakenOver();

    void opened(const Result<Opening>& opening);
    void inputChanged();
    void startSearch();
    void askForList();
    void takePage(const ListPage& page);
    void entriesHidden();
    void askForNews();
    void countMatches();
    void showNumber();
    void showMessage(const QString& message = {}); // in the place of the list; empty: the list
    void select(int row);
    int firstInView() const;
    void updateKeys();
    void showRowContents();
    void dropContents();

    HistoryService& m_service;
    AppearanceSource& m_scheme;
    const Wording m_wording;
    const Timings m_timings;
    Look m_look;
    ProgramIcons& m_icons;
    RowContents m_contents;
    EntryList* m_list;
    EntryDelegate* m_delegate;
    QuickPlace m_place;
    std::function<bool()> m_bring;
    std::optional<QSize> m_screenSize;

    bool m_isOutdated = true;
    bool m_isListAsked = false;
    bool m_isReopening = false; // the history, after a failure
    bool m_isTouched = false;   // the user has begun to choose: the rows stand still from now on
    bool m_hasNews = false;     // saved since the list was asked for
    bool m_areNewsAsked = false;
    bool m_isBusy = false;
    bool m_isSlow = false;
    bool m_isOpening = false; // the desktop is being asked for the program below
    quint64 m_question = 0;   // the last one
    bool m_wasActive = false; // since it was opened
    quint64 m_choice = 0;     // the number of the last one
    int m_copying = 0;        // entries asked for and not on the clipboard yet
    quint64 m_opening = 0;    // the same for the times it was opened
    bool m_isCopied = false;  // it is on the clipboard, and nobody has been told yet
    std::set<quint32> m_pressed; // the keys that have been pressed in the window and not released yet
    PasteDesktop* m_desktop = nullptr;
    Paste* m_paste = nullptr;
    Choosing m_choosing;
    std::optional<Target> m_target; // the program below, since the window was opened
    quint64 m_pasting = 0;          // the choice that is being pasted, 0: none
    quint64 m_pasteRun = 0;         // its number in Paste
    bool m_isPasteCopied = false;   // its entry is on the clipboard
    bool m_isPasteGoingOn = false;  // although the window closes
    QString m_closingWords;         // for the user, when it closes after copying
    CopyNotification m_notification;
    bool m_isLastNotTaken = false; // it says that the program below has not taken the entry
    Label* m_enter;                // what Enter does
    Label* m_shiftEnter;
    Label* m_tab;
    QWidget* m_copyHint; // only where Enter pastes
    QWidget* m_tabHint;
    QList<Action> m_waiting; // keys for the list that is on its way
    QString m_words;         // that the list was asked for with
    std::optional<qint64> m_matches; // if there are more than the list has rows
    QTimer m_searchDelay;
    QTimer m_keySilence; // while it is open only because a key is held
    QTimer m_searchingNotice;

    QVBoxLayout* m_rows;
    QWidget* m_top;
    FieldFrame* m_field;
    QLineEdit* m_search;
    Label* m_number;
    QWidget* m_area; // the place of the list
    EntryView* m_view;
    QScrollBar* m_bar;
    Label* m_message;
    Label* m_failure; // of a choice, over the last row
    QWidget* m_bottom;
    QList<QWidget*> m_hints; // the ones that go first when there is no room
};

} // namespace clip::app
