#pragma once

#include "controls.hpp"
#include "entry_delegate.hpp"
#include "entry_list.hpp"
#include "file_actions.hpp"
#include "filter_bar.hpp"
#include "hotkeys.hpp"
#include "notices.hpp"
#include "picture_saver.hpp"
#include "preview.hpp"
#include "program_icons.hpp"
#include "recording.hpp"
#include "recording_text.hpp"
#include "retention.hpp"
#include "row_contents.hpp"

#include <QTimer>
#include <QWidget>

#include <map>
#include <set>

class QLineEdit;
class QSplitter;
class QStackedWidget;

namespace clip::app {

bool openPlasmaHotkeys();

// What the window needs from outside. Tests and `clip-sample` replace parts of it.
struct Outside {
    QString markFolder = runtimeFolder();
    Decode decode = decodePicture;
    FreeMemory freeMemory = availableMemory;
    int decodingLimitMs = 10'000;
    LookUp lookUp = statFile;
    Drives drives = readDrives;
    int slowMs = 2'000;   // a file that has not answered by then could not be checked
    int staleMs = 30'000; // older states of files are checked again
    ChooseFile chooseFile = askForFile;
    WriteSome write = writeSome;
    Examine examine = examineFile;
    int fileManagerMs = 10'000;
    std::function<bool()> openHotkeySettings = openPlasmaHotkeys; // whether it could be started
    ProgramIcons::Read readPrograms = [] { return recorder::DesktopEntries::read(); };
};

class MainWindow : public QWidget {
    Q_OBJECT
public:
    struct Timings {
        int searchDelayMs = 150;
        int searchingNoticeMs = 300;
        int previewDelayMs = 50;
        int copiedNoticeMs = 2'000;
        int failureNoticeMs = 10'000;
        int undoMs = 10'000;
    };

    MainWindow(HistoryService& service, SchemeSource& scheme, const Wording& wording, const Clock& clock, const Timings& timings,
               const Outside& outside = {});

    // Without it the window shows nothing of recording. Call it before the history is opened.
    void attach(Recording& recording);
    void attach(Retention& retention);
    SchemeSource& scheme() const { return m_scheme; }
    // Names the key combinations in the menu, and says which are taken.
    void attach(Hotkeys& hotkeys);
    void openHistory();
    void showSettingsSetAside(const QString& keptFile);
    // Shows the window with an empty search and without filters; one that is already open only comes forward.
    void showFresh();
    // The same, but in any case with this search and without filters.
    void showWith(const QString& words);
    // Whether the list shows the result for the search and the filters as they are now.
    bool isUpToDate() const { return m_state == State::Open && !m_isOutdated; }
    // Whether the preview shows the selected entry.
    bool isPreviewUpToDate() const { return isUpToDate() && !m_isPreviewOutdated; }
    const RowContents& contents() const { return m_contents; }

    // What the small window uses too.
    ProgramIcons& icons() { return m_icons; }
    PictureReader& pictures() { return m_pictures; }
    FileChecker& files() { return m_files; }

signals:
    void closed();
    void quitWanted();
    void settingsWanted();

protected:
    bool event(QEvent* event) override;
    void changeEvent(QEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    enum class State { Opening, Open, Failed };

    QWidget* buildTop();
    QWidget* buildMiddle();
    QWidget* buildStatus();
    void updateLook();

    void inputChanged(int delayMs);
    void clearInput();
    void startSearch();
    // Reads the list again and selects the wanted entry, else the one selected now, or what has taken its place.
    // A recorded copy has been saved: the list takes it in without moving what the user looks at.
    void copySaved();
    void entriesHidden(); // by a limit or a clearing
    void showLargeSize();
    void askForNews();
    void takeNews(const News& news);
    void copiedAgain(const QList<EntrySummary>& entries); // a deleted one among them needs no undoing any more
    struct Place { // what the user looks at in the list
        bool isTop = true;
        int scrolled = 0;
        qint64 id = 0; // the first visible entry that will stay where it is
        int bottom = 0;
    };
    Place place(const std::function<bool(const EntrySummary&)>& isLeaving = {}) const;
    void hold(const Place& place);
    void readAgain(const std::optional<EntrySummary>& wanted = {});
    void askForList(const std::optional<EntrySummary>& keep, HistoryService::Sender sender = HistoryService::Sender::User);
    void loadMore();
    void showRowContents();
    void takePage(const ListPage& page, bool isFirst);
    void updatePreview(HistoryService::Sender sender = HistoryService::Sender::User);
    void showPicture(const EntrySummary& entry, HistoryService::Sender sender);
    void dropPicture();
    void showFileStates();
    void previewFailed(const EntrySummary& entry, StoreError error);
    void savePicture();
    void copyPaths();
    void act(void (FileActions::*action)(const FileDetails&, FileActions::Callback)); // on the chosen file
    void acted(const FileDetails& file, FileActions::Outcome outcome);
    // Copies the selected entry. If the list is outdated, waits for the new one and takes the entry selected there.
    void copy(bool plain);
    void changePin();
    void deleteEntry();
    void deletionDone(const Result<qint64>& deletion, const EntrySummary& entry, quint64 offer);
    void showOffer();
    void undo();
    void endOffer(); // the deleted entries are erased for good
    void showSaid(const QString& words = {}); // that something has been copied
    void selectNear(int row);
    void opened(const Result<Opening>& opening);
    void startNewHistory(); // the damaged file is kept
    void forgetHistory();   // what is known of the one before
    void reportDamage();
    enum class Reading { List, Preview };
    void reportReadFailure(Reading what, StoreError error, const std::function<void()>& again);
    void readingWorks(Reading what);
    void showReadFailure();
    void reportFailure(const Text& sentence, StoreError error);
    const EntrySummary* selected() const;
    void refreshCounts(HistoryService::Sender sender = HistoryService::Sender::User);
    void showCounts();
    void showRecording();
    void fitStatus(); // the hints go when there is no room for them beside the state
    void openMenu();
    void showHotkeys();
    void openHotkeySettings();
    void showPage();
    void select(int row);
    bool m_isPassingKey = false; // to the list, which hands it back if it has no use for it
    bool handleKey(QKeyEvent* event, QObject* origin);

    HistoryService& m_service;
    QPointer<Recording> m_recording;
    QPointer<Retention> m_retention;
    QPointer<Hotkeys> m_hotkeys;
    SchemeSource& m_scheme;
    const Wording m_wording;
    const Timings m_timings;
    Look m_look;

    ProgramIcons m_icons;
    PictureReader m_pictures;
    FileChecker m_files;
    RowContents m_contents;
    FileActions m_actions;
    const ChooseFile m_chooseFile;
    const std::function<bool()> m_openHotkeySettings;
    PictureSaver m_saver;
    QString m_saveFolder; // the last one the user chose

    // The large picture that is shown or on its way, and for which size of the screen.
    struct Large {
        qint64 id = 0;
        QSize box;
        bool operator==(const Large&) const = default;
    };
    Large m_large;
    std::optional<EntrySummary> m_shownFiles; // the entry whose files are shown

    State m_state = State::Opening;
    StoreError m_openingFailure = StoreError::Failed;
    struct ReadFailure {
        StoreError error;
        std::function<void()> again;
    };
    std::map<Reading, ReadFailure> m_readFailures; // the first one is shown
    bool m_isOutdated = true;  // the list belongs to an earlier input
    bool m_isListAsked = false;  // its first page is on its way
    bool m_isListFailed = false; // there is an input, but no result for it
    bool m_isForNews = false;  // asked for because of recorded copies, so what the user looks at must not move
    bool m_hasNews = false;    // saved since the list was asked for
    bool m_areNewsAsked = false; // they are on their way
    bool m_haveNewsFailed = false; // and that is reported
    QTimer m_newsPause;        // not more often than this
    bool m_isLoading = false;  // a further page is on its way
    bool m_mustSelect = false; // the entry to select has not been loaded yet
    std::optional<EntrySummary> m_keep; // to be selected again in the list that is on its way
    Query m_applied;           // what has been asked for last
    Query m_shown;             // what the list shows; another one after a failure
    quint64 m_listNumber = 0;   // grows with every list that is asked for
    quint64 m_searchNumber = 0; // grows with every change of search or filters
    std::optional<Counts> m_counts;
    bool m_isPreviewOutdated = true;
    QTimer m_previewDelay;
    std::optional<bool> m_waitingCopy; // whether plain

    // Deletions that can be undone together.
    struct Offer {
        QList<qint64> deletions;
        QList<EntrySummary> entries;
        int unconfirmed = 0;
        bool isUndoWanted = false; // as soon as all are confirmed
        // From when the first one was deleted. The entries can be put back only into the same list.
        quint64 list = 0;
        quint64 search = 0;
    };
    Offer m_offer;
    quint64 m_offerNumber = 0;
    std::set<quint64> m_undoneOffers; // closed before all was confirmed, but the user wanted the entries back
    QTimer m_undoTime;
    QTimer m_searchDelay;
    QTimer m_searchingNotice;
    bool m_isSlow = false;

    EntryList* m_list;
    EntryDelegate* m_delegate;
    EntryView* m_view;
    QLineEdit* m_search;
    Button* m_clearSearch;
    Label* m_count;
    FilterBar* m_filters;
    QSplitter* m_splitter;
    PreviewPane* m_preview;
    QStackedWidget* m_pages;
    Label* m_message;
    Button* m_messageButton;
    Button* m_pause;
    Button* m_menu;
    Label* m_recordingState;
    Label* m_status;
    QWidget* m_hints;
    Notices* m_notices;
};

} // namespace clip::app
