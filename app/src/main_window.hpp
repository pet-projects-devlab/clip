#pragma once

#include "controls.hpp"
#include "entry_delegate.hpp"
#include "entry_list.hpp"
#include "filter_bar.hpp"

#include <QTimer>
#include <QWidget>

class QLineEdit;
class QSplitter;
class QStackedWidget;

namespace clip::app {

class MainWindow : public QWidget {
    Q_OBJECT
public:
    struct Timings {
        int searchDelayMs = 150;
        int searchingNoticeMs = 300;
    };

    MainWindow(HistoryService& service, SchemeSource& scheme, const Wording& wording, const Clock& clock, const Timings& timings);

    void openHistory();
    // Shows the window with an empty search and without filters; one that is already open only comes forward.
    void showFresh();
    // Whether the list shows the result for the search and the filters as they are now.
    bool isUpToDate() const { return m_state == State::Open && !m_isOutdated; }

protected:
    void keyPressEvent(QKeyEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    enum class State { Opening, Open };

    QWidget* buildTop();
    QWidget* buildMiddle();
    QWidget* buildStatus();
    void updateLook();

    void inputChanged(int delayMs);
    void clearInput();
    void startSearch();
    void loadMore();
    void takePage(const ListPage& page, bool isFirst);
    void refreshCounts();
    void showCounts();
    void showPage();
    void select(int row);
    bool handleKey(QKeyEvent* event, QObject* origin);

    HistoryService& m_service;
    SchemeSource& m_scheme;
    const Wording m_wording;
    const Timings m_timings;
    Look m_look;

    State m_state = State::Opening;
    bool m_isOutdated = true;  // the list belongs to an earlier input
    bool m_isLoading = false;  // a further page is on its way
    bool m_mustSelect = false; // the entry to select has not been loaded yet
    Query m_applied;           // what the list shows
    std::optional<Counts> m_counts;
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
    QStackedWidget* m_pages;
    Label* m_message;
    Button* m_messageButton;
    Label* m_status;
};

} // namespace clip::app
