#include "main_window.hpp"

#include <QApplication>
#include <QBoxLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QSplitter>
#include <QStackedWidget>

namespace clip::app {

MainWindow::MainWindow(HistoryService& service, SchemeSource& scheme, const Wording& wording, const Clock& clock, const Timings& timings)
    : m_service(service), m_scheme(scheme), m_wording(wording), m_timings(timings),
      m_look(scheme.isDark(), QApplication::font()), m_list(new EntryList(wording, clock, this)),
      m_delegate(new EntryDelegate(m_look, this))
{
    setWindowTitle(QStringLiteral("Clip"));
    setWindowIcon(programIcon());

    auto* rows = new QVBoxLayout(this);
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setSpacing(0);
    const auto line = [] {
        auto* line = new Area(&Colours::line);
        line->setFixedHeight(1);
        return line;
    };
    rows->addWidget(buildTop());
    rows->addWidget(line());
    rows->addWidget(buildMiddle(), 1);
    rows->addWidget(line());
    rows->addWidget(buildStatus());

    m_searchDelay.setSingleShot(true);
    connect(&m_searchDelay, &QTimer::timeout, this, &MainWindow::startSearch);
    m_searchingNotice.setSingleShot(true);
    m_searchingNotice.setInterval(m_timings.searchingNoticeMs);
    connect(&m_searchingNotice, &QTimer::timeout, this, [this] {
        m_isSlow = true;
        showCounts();
    });
    connect(m_list, &EntryList::dayChanged, this, [this] {
        m_filters->setToday(m_list->today());
        const TimeChoice time = m_filters->filters().time;
        if (time != TimeChoice::Any && time != TimeChoice::Dates)
            inputChanged(0);
    });
    m_filters->setToday(m_list->today());

    updateLook();
    resize(m_look.px(1150), m_look.px(750));
}

QWidget* MainWindow::buildTop()
{
    auto* top = new QWidget;
    auto* rows = new QVBoxLayout(top);
    rows->setContentsMargins(m_look.px(16), m_look.px(14), m_look.px(16), m_look.px(12));
    rows->setSpacing(m_look.px(12));

    auto* field = new FieldFrame;
    field->setMinimumHeight(m_look.px(38));
    auto* columns = new QHBoxLayout(field);
    columns->setContentsMargins(m_look.px(14), 2, m_look.px(6), 2);
    columns->setSpacing(m_look.px(10));
    m_search = new QLineEdit;
    m_search->setObjectName(QStringLiteral("search"));
    m_search->setFrame(false);
    m_search->setMaxLength(1'000);
    m_search->setPlaceholderText(m_wording(text::searchHistory));
    m_search->setAccessibleName(m_wording(text::searchHistory));
    m_search->installEventFilter(this);
    field->setField(m_search);
    m_count = new Label(QStringLiteral("count"), 13, &Colours::mute);
    m_clearSearch = new Button(Button::Kind::IconOnly, QStringLiteral("clearSearch"));
    m_clearSearch->setSymbol(Icon::Close);
    m_clearSearch->setToolTip(m_wording(text::clearSearch));
    m_clearSearch->setAccessibleName(m_wording(text::clearSearch));
    m_clearSearch->hide();
    columns->addWidget(new Symbol(Icon::Search, &Colours::ink));
    columns->addWidget(m_search, 1);
    columns->addWidget(m_count);
    columns->addWidget(m_clearSearch);
    rows->addWidget(field);

    m_filters = new FilterBar(m_wording);
    rows->addWidget(m_filters);

    connect(m_search, &QLineEdit::textChanged, this, [this](const QString& text) {
        m_clearSearch->setVisible(!text.isEmpty());
        inputChanged(m_timings.searchDelayMs);
    });
    connect(m_clearSearch, &Button::clicked, this, [this] {
        m_search->clear();
        m_search->setFocus();
    });
    connect(m_filters, &FilterBar::changed, this, [this] { inputChanged(0); });
    connect(m_filters, &FilterBar::programsWanted, this, [this] {
        m_service.programs(this, [this](const Result<QList<Program>>& programs) {
            m_filters->showPrograms(programs ? programs.value() : QList<Program>());
        });
    });
    return top;
}

QWidget* MainWindow::buildMiddle()
{
    m_view = new EntryView;
    m_view->setObjectName(QStringLiteral("list"));
    m_view->setModel(m_list);
    m_view->setItemDelegate(m_delegate);
    m_view->setMinimumWidth(m_look.px(300));
    m_view->installEventFilter(this);
    connect(m_view, &EntryView::moreNeeded, this, &MainWindow::loadMore);

    m_splitter = new QSplitter;
    m_splitter->setChildrenCollapsible(false);
    m_splitter->addWidget(m_view);
    m_splitter->addWidget(new QWidget);
    m_splitter->setStretchFactor(0, 0);
    m_splitter->setStretchFactor(1, 1);
    m_splitter->setSizes({m_look.px(540), m_look.px(610)});

    auto* messagePage = new QWidget;
    auto* rows = new QVBoxLayout(messagePage);
    rows->setSpacing(m_look.px(16));
    m_message = new Label(QStringLiteral("message"), 16, &Colours::ink, QFont::DemiBold);
    m_message->setAlignment(Qt::AlignCenter);
    m_message->setWordWrap(true);
    m_messageButton = new Button(Button::Kind::Normal, QStringLiteral("messageButton"));
    connect(m_messageButton, &Button::clicked, this, [this] {
        clearInput();
        m_search->setFocus();
    });
    rows->addStretch();
    rows->addWidget(m_message);
    rows->addWidget(m_messageButton, 0, Qt::AlignHCenter);
    rows->addStretch();

    m_pages = new QStackedWidget;
    m_pages->addWidget(m_splitter);
    m_pages->addWidget(messagePage);
    return m_pages;
}

QWidget* MainWindow::buildStatus()
{
    auto* bar = new Area(&Colours::side);
    bar->setMinimumHeight(m_look.px(34));
    auto* columns = new QHBoxLayout(bar);
    columns->setContentsMargins(m_look.px(16), m_look.px(4), m_look.px(16), m_look.px(4));
    columns->setSpacing(m_look.px(6));
    m_status = new Label(QStringLiteral("status"), 13, &Colours::mute);
    columns->addWidget(m_status);
    columns->addStretch();
    const auto hint = [&](const QStringList& keys, const Text& meaning) {
        for (const QString& key : keys)
            columns->addWidget(new KeyCap(key));
        auto* label = new Label({}, 13, &Colours::mute);
        label->setText(m_wording(meaning));
        columns->addWidget(label);
        columns->addSpacing(m_look.px(6));
    };
    hint({QStringLiteral("↑"), QStringLiteral("↓")}, text::keysSelect);
    hint({QStringLiteral("Enter")}, text::keyCopy);
    hint({QStringLiteral("Esc")}, text::keyClear);
    hint({QStringLiteral("Del")}, text::keyDelete);
    return bar;
}

void MainWindow::updateLook()
{
    m_look = Look(m_scheme.isDark(), QApplication::font());
    setMinimumSize(m_look.px(800), m_look.px(500));
    setPalette(paletteOf(m_look.colours()));
    setFont(m_look.font(15));
    setStyleSheet(styleSheetOf(m_look));
    m_delegate->setLook(m_look);
    applyLook(this, m_look);
}

void MainWindow::openHistory()
{
    m_service.open(this, [this](const Result<Opening>& opening) {
        if (!opening)
            return;
        m_state = State::Open;
        startSearch();
    });
}

void MainWindow::showFresh()
{
    if (!isVisible()) {
        clearInput();
        inputChanged(0); // reads the list again also if nothing had been set
        m_search->setFocus();
    }
    if (isMinimized())
        showNormal();
    show();
    raise();
    activateWindow();
}

void MainWindow::clearInput()
{
    if (m_search->text().isEmpty() && m_filters->filters() == Filters())
        return;
    m_filters->clear();
    m_search->clear();
    inputChanged(0);
}

void MainWindow::inputChanged(int delayMs)
{
    m_isOutdated = true;
    m_searchDelay.start(delayMs);
}

void MainWindow::startSearch()
{
    m_searchDelay.stop();
    if (m_state != State::Open)
        return; // starts when the history is open
    m_isLoading = false; // the service drops it
    m_isSlow = false;
    m_searchingNotice.start();
    m_applied = queryFor(m_search->text(), m_filters->filters(), m_list->today());
    m_service.list(m_applied, {}, this, [this](const Result<ListPage>& page) {
        m_searchingNotice.stop();
        m_isSlow = false;
        if (!page)
            return;
        m_counts.reset(); // those of the earlier list
        showCounts();
        // While the user goes on typing, the result is shown but is not what is wanted.
        takePage(page.value(), true);
    });
    refreshCounts();
}

void MainWindow::takePage(const ListPage& page, bool isFirst)
{
    if (isFirst) {
        m_list->setWords(m_applied.words);
        m_list->reset(page);
        m_view->scrollToTop();
        m_mustSelect = true;
    } else {
        m_list->append(page);
    }
    if (m_mustSelect && (m_list->hasOthers() || !m_list->next())) {
        m_mustSelect = false;
        select(m_list->firstToSelect());
        if (!m_searchDelay.isActive())
            m_isOutdated = false;
        showPage();
    }
    if (m_mustSelect || (m_list->next() && !m_list->next()->pinnedDone))
        loadMore();
}

void MainWindow::loadMore()
{
    if (m_isLoading || !m_list->next())
        return;
    m_isLoading = true;
    m_service.list(m_applied, *m_list->next(), this, [this](const Result<ListPage>& page) {
        m_isLoading = false;
        if (page)
            takePage(page.value(), false);
    });
}

void MainWindow::refreshCounts()
{
    m_service.count(m_applied, this, [this](const Result<Counts>& counts) {
        m_counts = counts ? std::optional(counts.value()) : std::nullopt;
        showCounts();
    });
}

void MainWindow::showCounts()
{
    if (m_isSlow) {
        m_count->setText(m_wording(text::searching));
        return;
    }
    if (!m_counts) {
        m_count->clear();
        return;
    }
    const bool isLimited = !m_applied.words.trimmed().isEmpty() || !m_applied.types.isEmpty() || m_applied.pinnedOnly
        || m_applied.programId || m_applied.fromMs;
    const QString total = m_wording.count(text::entries, m_counts->total);
    m_count->setText(isLimited ? m_wording(text::foundOf, m_wording.number(m_counts->found), m_wording.number(m_counts->total)) : total);
    m_status->setText(m_wording(text::entriesAndSize, total, m_wording.size(m_counts->bytes)));
}

void MainWindow::showPage()
{
    const bool isEmpty = m_list->rowCount() == 0;
    const bool isLimited = !m_search->text().isEmpty() || m_filters->filters() != Filters();
    m_message->setText(m_wording(isLimited ? text::nothingFound : text::emptyHistory));
    m_messageButton->setLabel(m_wording(text::clearAll));
    m_messageButton->setVisible(isLimited);
    m_pages->setCurrentIndex(isEmpty ? 1 : 0);
}

void MainWindow::select(int row)
{
    if (row < 0)
        return;
    m_view->setCurrentIndex(m_list->index(row));
    m_view->scrollTo(m_view->currentIndex());
}

bool MainWindow::handleKey(QKeyEvent* event, QObject* origin)
{
    const Qt::KeyboardModifiers modifiers = event->modifiers() & ~Qt::KeypadModifier;
    if (modifiers == Qt::NoModifier) {
        switch (event->key()) {
        case Qt::Key_Escape:
            clearInput();
            return true;
        case Qt::Key_Up:
        case Qt::Key_Down:
        case Qt::Key_PageUp:
        case Qt::Key_PageDown: {
            if (origin == m_view)
                return false;
            QKeyEvent copy(event->type(), event->key(), event->modifiers(), event->text(), event->isAutoRepeat());
            QApplication::sendEvent(m_view, &copy);
            return true;
        }
        default:
            break;
        }
    }
    if (modifiers == Qt::ControlModifier && event->key() == Qt::Key_F) {
        m_search->setFocus();
        m_search->selectAll();
        return true;
    }
    return false;
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::KeyPress && handleKey(static_cast<QKeyEvent*>(event), watched))
        return true;
    return QWidget::eventFilter(watched, event);
}

void MainWindow::keyPressEvent(QKeyEvent* event)
{
    if (!handleKey(event, this))
        QWidget::keyPressEvent(event);
}

} // namespace clip::app
