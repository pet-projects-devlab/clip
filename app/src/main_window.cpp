#include "main_window.hpp"
#include "clipboard.hpp"
#include "entry_copy.hpp"
#include "offered_entry.hpp"

#include <QApplication>
#include <QBoxLayout>
#include <QClipboard>
#include <QCloseEvent>
#include <QContextMenuEvent>
#include <QDir>
#include <QFileInfo>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QProcess>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QScreen>
#include <QSplitter>
#include <QStackedWidget>
#include <QStandardPaths>

#include <utility>

namespace clip::app {

bool openPlasmaHotkeys()
{
    return QProcess::startDetached(QStringLiteral("systemsettings"), {QStringLiteral("kcm_keys")});
}

MainWindow::MainWindow(HistoryService& service, AppearanceSource& scheme, const Wording& wording, const Clock& clock, const Timings& timings,
                       const Outside& outside)
    : m_service(service), m_scheme(scheme), m_wording(wording), m_timings(timings),
      m_look(scheme.look()),
      m_icons(outside.readPrograms), m_pictures(outside.markFolder, outside.decode, outside.freeMemory, outside.decodingLimitMs),
      m_files(outside.lookUp, outside.drives, outside.slowMs), m_contents(service, m_pictures, m_files, outside.staleMs),
      m_actions(m_files, outside.examine, outside.fileManagerMs),
      m_chooseFile(outside.chooseFile), m_openHotkeySettings(outside.openHotkeySettings), m_saver(outside.write),
      m_list(new EntryList(wording, clock, this)),
      m_delegate(new EntryDelegate(m_look, this))
{
    m_list->setContents(m_contents);
    m_delegate->setIcons(m_icons);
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
    m_notices = new Notices(m_wording);
    connect(m_notices, &Notices::focusLost, this, [this] { m_search->setFocus(); });
    rows->addWidget(m_notices);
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
    m_previewDelay.setSingleShot(true);
    m_previewDelay.setInterval(m_timings.previewDelayMs);
    connect(&m_previewDelay, &QTimer::timeout, this, [this] { updatePreview(); });
    connect(&m_scheme, &AppearanceSource::changed, this, &MainWindow::updateLook);
    m_settled.setSingleShot(true);
    m_settled.setInterval(0);
    connect(&m_settled, &QTimer::timeout, this, [this] { keepInView(std::exchange(m_leastInView, InView::No)); });
    connect(m_view->verticalScrollBar(), &QScrollBar::rangeChanged, this, [this] { keepInView(m_leastInView); }); // it has another height
    m_newsPause.setSingleShot(true);
    m_newsPause.setInterval(250);
    connect(&m_newsPause, &QTimer::timeout, this, &MainWindow::askForNews);
    connect(m_list, &EntryList::dayChanged, this, [this] {
        m_filters->setToday(m_list->today());
        const TimeChoice time = m_filters->filters().time;
        if (time != TimeChoice::Any && time != TimeChoice::Dates)
            inputChanged(0);
        updatePreview(); // it names the day
    });
    m_filters->setToday(m_list->today());

    m_undoTime.setSingleShot(true);
    m_undoTime.setInterval(m_timings.undoMs);
    connect(&m_undoTime, &QTimer::timeout, this, &MainWindow::endOffer);
    new FocusRing(this);
    connect(&m_service, &HistoryService::opened, this, &MainWindow::opened);
    connect(&m_service, &HistoryService::entriesHidden, this, &MainWindow::entriesHidden);

    updateLook();
    m_wording.keep(this, [this] {
        m_search->setPlaceholderText(m_wording(text::searchHistory));
        m_search->setAccessibleName(m_wording(text::searchHistory));
        m_clearSearch->setToolTip(m_wording(text::clearSearch));
        m_clearSearch->setAccessibleName(m_wording(text::clearSearch));
        m_menu->setToolTip(m_wording(text::menu));
        m_menu->setAccessibleName(m_wording(text::menu));
    });
    m_wording.onChange(this, [this] { showLanguage(); }); // after everything in the window has changed
}

void MainWindow::showLanguage()
{
    m_leastInView = std::max(m_leastInView, selectedInView());
    m_settled.start();
    showCounts();
    if (m_recording)
        showRecording();
    if (m_pages->currentIndex() == 1) // else it is set when that page is shown
        showPage();
    showHint();
    if (isUpToDate()) {
        m_isPreviewOutdated = true;
        updatePreview();
    }
    fitStatus();
}

QWidget* MainWindow::buildTop()
{
    auto* top = new QWidget;
    auto* rows = new QVBoxLayout(top);
    setMeasures(rows, {16, 14, 16, 12}, 12);

    auto* field = new FieldFrame;
    setLeastSize(field, 0, 38);
    auto* columns = new QHBoxLayout(field);
    m_search = new QLineEdit;
    m_search->setObjectName(QStringLiteral("search"));
    m_search->setFrame(false);
    m_search->setMaxLength(1'000);
    m_search->installEventFilter(this);
    field->setField(m_search);
    m_count = new Label(QStringLiteral("count"), 13, &Colours::mute);
    m_clearSearch = new Button(Button::Kind::IconOnly, QStringLiteral("clearSearch"));
    m_clearSearch->setSymbol(Icon::Close);
    m_clearSearch->hide();
    columns->addWidget(new Symbol(Icon::Search, &Colours::ink));
    columns->addWidget(m_search, 1);
    columns->addWidget(m_count);
    columns->addWidget(m_clearSearch);
    // Without the button the count stands at the edge.
    const auto setCountMargin = [this, field, columns] {
        setMeasures(columns, {14, 2, m_clearSearch->isHidden() ? 14.0 : 6.0, 2}, 10);
        applyLook(field, m_look);
    };
    auto* line = new QHBoxLayout;
    setMeasures(line, {}, 8);
    line->addWidget(field, 1);
    m_pause = new Button(Button::Kind::Normal, QStringLiteral("pauseRecording"));
    connect(m_pause, &Button::clicked, this, [this] { m_recording->setPaused(!m_recording->isPaused()); });
    m_menu = new Button(Button::Kind::IconOnly, QStringLiteral("menu"));
    m_menu->setSymbol(Icon::Menu);
    connect(m_menu, &Button::clicked, this, &MainWindow::openMenu);
    for (Button* button : {m_pause, m_menu}) {
        button->hide(); // until there is something to record
        line->addWidget(button);
    }
    rows->addLayout(line);

    m_filters = new FilterBar(m_wording, m_icons);
    rows->addWidget(m_filters);

    connect(m_search, &QLineEdit::textChanged, this, [this, setCountMargin](const QString& text) {
        m_clearSearch->setVisible(!text.isEmpty());
        setCountMargin();
        inputChanged(m_timings.searchDelayMs);
    });
    connect(m_clearSearch, &Button::clicked, this, [this] {
        m_search->clear();
        m_search->setFocus();
    });
    setCountMargin();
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
    setLeastSize(m_view, 300, 0);
    m_view->installEventFilter(this);
    m_view->viewport()->installEventFilter(this); // for the mouse
    connect(m_view, &EntryView::moreNeeded, this, &MainWindow::loadMore);
    connect(m_view, &EntryView::rested, this, &MainWindow::showRowContents);
    connect(&m_icons, &ProgramIcons::changed, m_view->viewport(), qOverload<>(&QWidget::update));
    connect(&m_contents, &RowContents::changed, this, [this](qint64 id) {
        if (const int row = m_list->rowOf(id); row >= 0)
            m_view->update(m_list->index(row)); // its height stays, so nothing is laid out again
        if (m_shownFiles && m_shownFiles->id == id)
            showFileStates();
    });

    m_splitter = new QSplitter;
    m_splitter->setChildrenCollapsible(false);
    m_splitter->addWidget(m_view);
    m_preview = new PreviewPane(m_wording, m_icons);
    m_splitter->addWidget(m_preview);
    m_preview->findChild<PreviewView*>()->installEventFilter(this); // it would keep Ctrl+C for itself
    m_preview->findChild<FileList*>()->installEventFilter(this);
    connect(m_preview, &PreviewPane::copyWanted, this, [this](bool plain) { copy({plain ? Form::Plain : Form::Whole}); });
    connect(m_preview, &PreviewPane::pinWanted, this, &MainWindow::changePin);
    connect(m_preview, &PreviewPane::deleteWanted, this, &MainWindow::deleteEntry);
    connect(m_preview, &PreviewPane::saveWanted, this, &MainWindow::savePicture);
    connect(m_preview, &PreviewPane::copyPathWanted, this, &MainWindow::copyPaths);
    connect(m_preview, &PreviewPane::openWanted, this, [this] { act(&FileActions::open); });
    connect(m_preview, &PreviewPane::showInFolderWanted, this, [this] { act(&FileActions::show); });
    connect(m_view->selectionModel(), &QItemSelectionModel::currentChanged, this, [this] {
        m_waitingCopy.reset();
        if (m_isListFailed && !m_searchDelay.isActive())
            m_isOutdated = false; // the user goes on with the list that is still there
        m_isPreviewOutdated = true;
        m_mustFocusFiles = false;
        m_previewDelay.start();
    });
    m_splitter->setStretchFactor(0, 0);
    m_splitter->setStretchFactor(1, 1);

    auto* messagePage = new QWidget;
    auto* rows = new QVBoxLayout(messagePage);
    setMeasures(rows, {9, 9, 9, 9}, 16);
    m_message = new Label(QStringLiteral("message"), 16, &Colours::ink, QFont::DemiBold);
    m_message->setAlignment(Qt::AlignCenter);
    m_message->setWordWrap(true);
    m_messageButton = new Button(Button::Kind::Normal, QStringLiteral("messageButton"));
    connect(m_messageButton, &Button::clicked, this, [this] {
        if (m_state == State::Failed)
            openHistory();
        else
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
    setLeastSize(bar, 0, 34);
    auto* columns = new QHBoxLayout(bar);
    setMeasures(columns, {16, 4, 16, 4}, 6);
    m_recordingState = new Label(QStringLiteral("recordingState"), 13, &Colours::ink);
    m_recordingState->hide();
    columns->addWidget(m_recordingState);
    columns->addWidget(new Gap(4));
    m_status = new Label(QStringLiteral("status"), 13, &Colours::mute);
    columns->addWidget(m_status);
    columns->addStretch();
    m_hints = new QWidget;
    columns->addWidget(m_hints);
    columns = new QHBoxLayout(m_hints);
    setMeasures(columns, {}, 6);
    const auto hint = [&](const QStringList& keys, const Text& meaning) {
        auto* part = new QWidget;
        auto* row = new QHBoxLayout(part);
        setMeasures(row, {0, 0, 6, 0}, 6);
        for (const QString& key : keys)
            row->addWidget(new KeyCap(key));
        auto* label = new Label({}, 13, &Colours::mute);
        if (&meaning != &text::keyCopy) // that changes, see showHint()
            m_wording.keep(label, [this, label, &meaning] { label->setText(m_wording(meaning)); });
        else
            label->setText(m_wording(meaning));
        row->addWidget(label);
        columns->addWidget(part);
        m_hintParts.prepend(part);
        return label;
    };
    hint({QStringLiteral("↑"), QStringLiteral("↓")}, text::keysSelect);
    m_enter = hint({QStringLiteral("Enter")}, text::keyCopy);
    m_enter->setObjectName(QStringLiteral("enterHint"));
    hint({QStringLiteral("Esc")}, text::keyClear);
    hint({QStringLiteral("Del")}, text::keyDelete);
    m_hintParts.removeOne(m_enter->parentWidget()); // goes with all of them
    return bar;
}

MainWindow::InView MainWindow::selectedInView() const
{
    const QModelIndex current = m_view->currentIndex();
    const QRect area = current.isValid() ? m_view->visualRect(current) : QRect();
    const int height = m_view->viewport()->height();
    if (area.isEmpty() || area.bottom() < 0 || area.top() >= height)
        return InView::No;
    return area.top() >= 0 && area.bottom() < height ? InView::Whole : InView::Partly;
}

void MainWindow::keepInView(InView least)
{
    if (selectedInView() < least)
        m_view->scrollTo(m_view->currentIndex());
}

// What the user looks at stays: the first row in view, and the selected one if it can be seen.
void MainWindow::updateLook()
{
    const Appearance& chosen = m_scheme.chosen();
    const bool isNewLook = !m_shownAppearance || m_scheme.look() != m_look;
    if (!isNewLook && chosen.density == m_shownAppearance->density && chosen.hasRowDetails == m_shownAppearance->hasRowDetails
        && chosen.hasPreview == m_shownAppearance->hasPreview)
        return; // it concerns another window
    m_shownAppearance = chosen;
    const Place before = place();
    const auto areaOf = [this](int row) { return row < 0 ? QRect() : m_view->visualRect(m_list->index(row)); };
    const int offset = areaOf(m_list->rowOf(before.id)).top();
    const InView least = std::max(m_leastInView, selectedInView());

    showLook();
    if (m_list->rowCount() > 0) {
        m_view->doItemsLayout();
        QScrollBar* bar = m_view->verticalScrollBar();
        if (before.isTop) {
            bar->setValue(bar->minimum());
        } else if (const QRect now = areaOf(m_list->rowOf(before.id)); !now.isEmpty()) {
            bar->setValue(bar->value() + now.top() - std::max(offset, 1 - now.height()));
        }
        keepInView(least);
        m_leastInView = least;
        m_settled.start();
    }
    if (isUpToDate() && (isNewLook || m_isPreviewOutdated)) { // the text of the preview has the colours in it
        m_isPreviewOutdated = true;
        updatePreview();
    }
    fitStatus();
}

void MainWindow::setLeastSizes() { setMinimumSize(leastWindowSize(m_look, 800, 500, roomFor(*this))); }

void MainWindow::setStartingSize()
{
    resize(leastWindowSize(m_look, 1150, 750, roomFor(*this))); // never larger than the screen
    m_splitter->setSizes({m_look.px(540), m_look.px(610)});
}

void MainWindow::showLook()
{
    m_look = m_scheme.look();
    setLeastSizes();
    if (!m_wasShown)
        setStartingSize();
    // Not of this window only: menus and dialogs need it too, and below a style sheet nothing is inherited.
    QApplication::setPalette(paletteOf(m_look.colours()));
    setFont(m_look.font(15));
    setStyleSheet(styleSheetOf(m_look));
    QPalette ofList = QApplication::palette();
    ofList.setColor(QPalette::Base, m_look.colours().win);
    m_view->viewport()->setPalette(ofList);
    applyLook(this, m_look);
    const Appearance& chosen = m_scheme.chosen();
    m_list->setHasDetails(chosen.hasRowDetails);
    m_delegate->set(m_look, {.density = chosen.density, .hasDetails = chosen.hasRowDetails});
    m_icons.refresh(); // the theme of the icons may have changed with the colours
    if (std::exchange(m_isPreviewChosen, chosen.hasPreview) != chosen.hasPreview)
        setPreviewShown(chosen.hasPreview);
}

void MainWindow::attach(Recording& recording)
{
    m_recording = &recording;
    connect(&recording, &Recording::changed, this, &MainWindow::showRecording);
    connect(&recording, &Recording::saved, this, &MainWindow::copySaved);
    connect(m_notices, &Notices::dismissed, &recording, [&recording](Notices::Kind kind) {
        if (kind == Notices::Kind::Unrecorded)
            recording.dismissReport();
        else if (kind == Notices::Kind::CopiedTooOften)
            recording.dismissLoop();
    });
    connect(m_notices, &Notices::dismissed, this, [this](Notices::Kind kind) {
        m_isOlderDismissed = m_isOlderDismissed || kind == Notices::Kind::ExtensionOlder;
        m_isQtDismissed = m_isQtDismissed || kind == Notices::Kind::OtherQt;
    });
    for (QWidget* widget : std::initializer_list<QWidget*>{m_pause, m_menu, m_recordingState})
        widget->show();
    showRecording();
}

void MainWindow::attach(Hotkeys& hotkeys)
{
    m_hotkeys = &hotkeys;
    connect(&hotkeys, &Hotkeys::changed, this, &MainWindow::showHotkeys);
    connect(m_notices, &Notices::dismissed, &hotkeys, [&hotkeys](Notices::Kind kind) {
        if (kind == Notices::Kind::HotkeyTaken)
            hotkeys.dismissReport();
    });
    showHotkeys();
}

void MainWindow::attach(PasteDesktop& desktop, Paste& paste)
{
    m_desktop = &desktop;
    m_paste = &paste;
    connect(&desktop, &PasteDesktop::changed, this, &MainWindow::showPasting);
    connect(&paste, &Paste::closeWindow, this, &MainWindow::closeForPaste);
    connect(&paste, &Paste::finished, this, &MainWindow::pasteFinished);
    connect(&paste, &Paste::takenOver, this, [this] {
        if (m_pasting == Pasting::Choosing && m_paste->run() == m_pasteRun)
            dropPaste();
    });
    connect(&paste, &Paste::takenLate, this, [this] {
        if (std::exchange(m_isLastNotTaken, false) && m_paste->run() == m_pasteRun)
            m_notification.withdraw();
    });
    connect(&m_held, &HeldKeys::released, this, &MainWindow::closeIfDone);
    // The release of a key can get lost on its way through the desktop. Seen once on GNOME; the window stayed for good.
    m_keySilence.setSingleShot(true);
    m_keySilence.setInterval(m_timings.silentKeyMs);
    connect(&m_keySilence, &QTimer::timeout, this, [this] {
        if (m_pasting == Pasting::Ending && !m_held.forget())
            m_keySilence.start();
    });
    showPasting();
}

// What was used last and can be pasted into.
std::optional<Target> MainWindow::target() const
{
    auto last = m_desktop ? m_desktop->lastUsed() : std::nullopt;
    return last && last->canPaste ? last : std::nullopt;
}

void MainWindow::setChoosing(const Choosing& choosing)
{
    m_choosing = choosing;
    showHint();
}

void MainWindow::showHint()
{
    const auto into = m_choosing.pastes ? target() : std::nullopt;
    const QString hint = choiceWords(m_choosing, into.has_value(), into ? into->name : QString(), m_wording).enter;
    if (hint == m_enter->text())
        return;
    const Keys keys = copyKeys();
    m_preview->setKeys(keys.whole, keys.plain);
    m_enter->setText(hint);
    fitStatus();
}

// Buttons and menu only copy, so they name Enter only while it does the same.
MainWindow::Keys MainWindow::copyKeys() const
{
    const QString enter = QStringLiteral("Enter"), ctrlC = QStringLiteral("Ctrl+C");
    if (m_choosing.pastes && target())
        return {ctrlC, {}};
    return m_choosing.isPlain ? Keys{ctrlC, enter} : Keys{enter, QStringLiteral("Shift+Enter")};
}

void MainWindow::showPasting()
{
    if (!m_desktop || !isVisible())
        return;
    showHint();
    if (m_desktop->access() == PasteDesktop::Access::Refused && !std::exchange(m_isRefusalTold, true))
        m_notices->show(Notices::Kind::PasteRefused, [this] { return m_wording(text::pasteRefused); });
}

void MainWindow::showHotkeys()
{
    const auto isAnswered = [this](Function function) {
        const HotkeyState state = m_hotkeys->state(function);
        return state.isTaken || !state.works.isEmpty();
    };
    if (m_isTurningOn && (isAnswered(Function::Quick) || isAnswered(Function::History))) {
        m_isTurningOn = false;
        if (const QString ready = readyText(*m_hotkeys, m_wording); !ready.isEmpty()) {
            m_notices->show(Notices::Kind::HotkeysReady, [this, ready] {
                const QString now = m_hotkeys ? readyText(*m_hotkeys, m_wording) : QString();
                return now.isEmpty() ? ready : now; // the keys may be gone when the language changes
            });
        }
    }
    const auto taken = [this] { return m_hotkeys && !m_hotkeys->isReportDismissed() ? takenText(*m_hotkeys, m_wording) : QString(); };
    if (taken().isEmpty()) {
        m_notices->hide(Notices::Kind::HotkeyTaken);
        return;
    }
    Notices::Action action;
    if (m_hotkeys->kind() == Hotkeys::Kind::Plasma)
        action = {&text::openSettings, {}, [this] { openHotkeySettings(); }};
    m_notices->show(Notices::Kind::HotkeyTaken, taken, action);
}

void MainWindow::openHotkeySettings()
{
    if (!m_openHotkeySettings())
        m_notices->showFor(m_timings.failureNoticeMs, Notices::Kind::ChangeFailed, m_wording(text::settingsNotOpened));
}

void MainWindow::attach(Retention& retention)
{
    m_retention = &retention;
    connect(&retention, &Retention::changed, this, &MainWindow::showLargeSize);
    connect(&retention, &Retention::aboutToDeleteAll, this, &MainWindow::endOffer);
    connect(m_notices, &Notices::dismissed, &retention, [&retention](Notices::Kind kind) {
        if (kind == Notices::Kind::HistoryLarge)
            retention.dismissLargeSize();
        else if (kind == Notices::Kind::ProgramsNameless)
            retention.settings().setNamelessTold(true);
    });
    connect(&retention.settings(), &Settings::changed, this, &MainWindow::showNameless);
    showNameless();
}

void MainWindow::showUpdate(bool isWaiting)
{
    if (isWaiting)
        m_notices->show(Notices::Kind::Updated, [this] { return m_wording(text::newVersionWaits); });
    else
        m_notices->hide(Notices::Kind::Updated);
}

void MainWindow::showLargeSize()
{
    const std::optional<qint64> size = m_retention ? m_retention->largeSize() : std::nullopt;
    if (!size) {
        m_notices->hide(Notices::Kind::HistoryLarge);
        return;
    }
    m_notices->show(Notices::Kind::HistoryLarge, [this, size = *size] { return m_wording(text::historyLarge, m_wording.size(size)); },
                    {&text::setUp, {}, [this] { emit settingsWanted(SettingsPage::History); }});
    if (isVisible() && !isMinimized())
        m_retention->largeSizeSeen();
}

// That exclusions do nothing now.
void MainWindow::showNameless()
{
    if (!m_recording)
        return;
    const bool isExcluding = m_retention && !m_retention->settings().exclusions().isEmpty();
    if (m_recording->doesNotFitQt() && !m_isQtDismissed)
        m_notices->show(Notices::Kind::OtherQt, [this, isExcluding] {
            return m_wording(text::otherQt) + (isExcluding ? u' ' + m_wording(text::exclusionsNeedPackage) : QString());
        });
    else
        m_notices->hide(Notices::Kind::OtherQt);
    if (!m_retention)
        return;
    Settings& settings = m_retention->settings();
    if (m_recording->areNamesWorking())
        settings.setNamelessTold(false);
    if (isExcluding && !m_recording->doesNotFitQt() && m_recording->state() == Recording::State::On && m_recording->areNamesMissing() && !settings.isNamelessTold())
        m_notices->show(Notices::Kind::ProgramsNameless, [this] { return m_recording ? namelessText(*m_recording, m_wording) : QString(); });
    else
        m_notices->hide(Notices::Kind::ProgramsNameless);
}

void MainWindow::showRecording()
{
    const Recording::State state = m_recording->state();
    const bool isGivenUp = m_recording->isRecorderGivenUp();
    m_recordingState->setText(recordingText(*m_recording, m_wording));
    const bool isGood = state != Recording::State::NotWorking && state != Recording::State::Unsupported;
    m_recordingState->setColour(isGood ? &Colours::ink : &Colours::later);
    fitStatus();

    const bool isPaused = m_recording->isPaused();
    const QString action = m_wording(isPaused ? text::resumeRecording : text::pauseRecording);
    m_pause->setSymbol(isPaused ? Icon::Resume : Icon::Pause);
    m_pause->setLabel(action);
    m_pause->setAccessibleName(action);
    m_pause->setEnabled(state != Recording::State::Unsupported);

    if (m_recording->trouble() == StoreError::Damaged)
        reportDamage();
    if (isGivenUp && state == Recording::State::NotWorking)
        m_notices->show(Notices::Kind::RecorderGone, [this] { return m_wording(text::recordingFails, m_wording(text::reasonRecorder)) + u'.'; },
                        {&text::tryAgain, {}, [this] { m_recording->startRecorderAgain(); }});
    else
        m_notices->hide(Notices::Kind::RecorderGone);
    if (const auto extension = m_recording->extensionTrouble()) {
        Notices::Action action;
        if (extension->trouble == GnomeExtension::Trouble::Off)
            action = {&text::turnOnExtension, {}, [this] {
                m_isTurningOn = true;
                m_recording->turnOnExtension();
            }};
        m_notices->show(Notices::Kind::Extension, [this, reason = *extension] { return extensionText(reason, m_wording); }, action);
    } else {
        m_notices->hide(Notices::Kind::Extension);
    }
    if (m_recording->isExtensionOlder() && !m_isOlderDismissed)
        m_notices->show(Notices::Kind::ExtensionOlder, [this] { return m_wording(text::extensionOlder); });
    else
        m_notices->hide(Notices::Kind::ExtensionOlder);
    showNameless();
    const Recording::Report report = m_recording->report();
    if (reportText(report, m_wording).isEmpty())
        m_notices->hide(Notices::Kind::Unrecorded);
    else
        m_notices->show(Notices::Kind::Unrecorded, [this, report] { return reportText(report, m_wording); });
    if (report.loop)
        m_notices->show(Notices::Kind::CopiedTooOften, [this] { return m_wording(text::copiedTooOften); });
    else
        m_notices->hide(Notices::Kind::CopiedTooOften);
}

void MainWindow::openMenu()
{
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    if (m_hotkeys) {
        QList<Function> functions{Function::Quick, Function::History};
        if (const auto kind = m_hotkeys->kind(); kind != Hotkeys::Kind::None && kind != Hotkeys::Kind::Gnome)
            functions << Function::Plain; // elsewhere it does not exist
        for (const Function function : std::as_const(functions)) {
            connect(menu->addAction(menuText(*m_hotkeys, function, m_wording)), &QAction::triggered, this, [this, function] {
                if (m_hotkeys && m_hotkeys->kind() == Hotkeys::Kind::Plasma)
                    openHotkeySettings();
                else
                    m_notices->show(Notices::Kind::HotkeyHelp, [this, function] { return helpText(function, m_wording); });
            });
        }
        menu->addSeparator();
    }
    QAction* preview = menu->addAction(m_wording(m_isPreviewShown ? text::hidePreview : text::showPreview));
    preview->setObjectName(QStringLiteral("preview"));
    preview->setShortcut(Qt::Key_F9); // like the next one
    connect(preview, &QAction::triggered, this, &MainWindow::turnPreview);
    QAction* settings = menu->addAction(m_wording(text::settingsMore));
    settings->setObjectName(QStringLiteral("settings"));
    settings->setShortcut(Qt::CTRL | Qt::Key_Comma); // to be seen; the key is taken in handleKey()
    connect(settings, &QAction::triggered, this, [this] { emit settingsWanted(); }, Qt::QueuedConnection); // after the menu has gone
    connect(menu->addAction(m_wording(text::quit)), &QAction::triggered, this, &MainWindow::quitWanted);
    const QPoint corner = m_menu->mapToGlobal(QPoint(m_menu->width(), m_menu->height()));
    menu->popup(corner - QPoint(menu->sizeHint().width(), 0));
}

bool MainWindow::takeContextMenu(const QContextMenuEvent& event, const QObject* origin)
{
    if (event.reason() == QContextMenuEvent::Keyboard) {
        if (origin != m_search && origin != m_view)
            return false;
        openEntryMenu({});
        return true;
    }
    if (origin != m_view->viewport())
        return false; // the search field has a menu of its own
    const QModelIndex index = m_view->indexAt(event.pos());
    if (index.isValid() && isUpToDate() && !isPastingHere()) {
        m_view->setCurrentIndex(index);
        openEntryMenu(event.globalPos());
    }
    return true;
}

void MainWindow::openEntryMenu(const std::optional<QPoint>& place)
{
    const EntrySummary* entry = selected();
    if (!isUpToDate() || !entry || isPastingHere() || (m_entryMenu && m_entryMenu->isVisible()))
        return;
    const Keys keys = copyKeys();
    const bool isRead = m_isPreviewShown && isPreviewUpToDate();
    m_entryMenu = makeEntryMenu(*entry, {isRead ? m_preview->offersPlain() : seemsFormatted(*entry), m_isPreviewShown, keys.whole, keys.plain},
                                m_wording, this, [this, id = entry->id](EntryAction action) { actFor(id, action); });
    if (place) {
        m_entryMenu->popup(*place);
        return;
    }
    m_view->scrollTo(m_view->currentIndex());
    m_entryMenu->popup(m_view->viewport()->mapToGlobal(m_view->visualRect(m_view->currentIndex()).bottomLeft()));
    m_entryMenu->setActiveAction(m_entryMenu->actions().constFirst());
}

void MainWindow::actFor(qint64 id, EntryAction action)
{
    if (action == EntryAction::TurnPreview) {
        turnPreview();
        return;
    }
    const EntrySummary* entry = selected();
    if (!isUpToDate() || !entry || entry->id != id)
        return; // it has left the list while the menu was open
    const auto file = [&](void (FileActions::*how)(const FileDetails&, FileActions::Callback)) {
        if (entry->fileCount == 1)
            actOnOnly(how, id);
        else if (isPreviewUpToDate())
            act(how);
    };
    switch (action) {
    case EntryAction::Copy: copy({}); break;
    case EntryAction::CopyPlain: copy({Form::Plain}); break;
    case EntryAction::SavePicture: savePicture(); break;
    case EntryAction::CopyPaths: copyPaths(); break;
    case EntryAction::Open: file(&FileActions::open); break;
    case EntryAction::ShowInFolder: file(&FileActions::show); break;
    case EntryAction::ChooseFile:
        if (!m_isPreviewShown)
            turnPreview();
        m_mustFocusFiles = !isPreviewUpToDate();
        if (!m_mustFocusFiles)
            m_preview->focusFiles();
        break;
    case EntryAction::Pin: changePin(); break;
    case EntryAction::Delete: deleteEntry(); break;
    case EntryAction::TurnPreview: break;
    }
}

void MainWindow::openHistory()
{
    m_service.open(this, {}); // the answer comes by the signal, like that of an opening nobody here has asked for
}

void MainWindow::showSettingsSetAside(const QString& keptFile)
{
    m_notices->show(Notices::Kind::SettingsSetAside,
                    [this, keptFile] { return m_wording(text::settingsSetAside, keptFile) + u' ' + m_wording(text::ownExclusionsLost); },
                    {&text::setUp, {}, [this] { emit settingsWanted(SettingsPage::Privacy); }});
}

void MainWindow::opened(const Result<Opening>& opening)
{
    if (!opening) {
        m_waitingCopy.reset();
        m_state = State::Failed;
        m_openingFailure = opening.error();
        showPage();
        return;
    }
    m_state = State::Open;
    if (opening.value().isEmptied)
        forgetHistory();
    if (opening.value().damagedFile) {
        forgetHistory();
        m_notices->show(Notices::Kind::SetAside, [this, file = *opening.value().damagedFile] { return m_wording(text::setAside, file); });
    }
    startSearch();
}

void MainWindow::startNewHistory()
{
    forgetHistory();
    if (m_recording)
        m_recording->startNewHistory();
    else
        m_service.replaceDamaged(this, {});
}

void MainWindow::forgetHistory()
{
    // What can be undone belongs to the damaged history.
    m_offer = {};
    ++m_offerNumber;
    m_undoTime.stop();
    m_readFailures.clear();
    for (const auto kind : {Notices::Kind::UndoOffer, Notices::Kind::DamageFound, Notices::Kind::ReadFailed, Notices::Kind::ChangeFailed})
        m_notices->hide(kind);
    m_waitingCopy.reset();
    m_isListFailed = false;
    m_isOutdated = true;
    m_actions.cancel();
    m_preview->setWaiting(false);
    m_contents.clear(); // the numbers of the entries begin again
    dropPicture();
    m_pictures.forgetCrashes();
}

void MainWindow::reportDamage()
{
    const bool isCopyWaiting = m_recording && m_recording->trouble() == StoreError::Damaged && m_recording->waitingCopies() > 0;
    m_notices->show(Notices::Kind::DamageFound, [this, isCopyWaiting] { return m_wording(isCopyWaiting ? text::damageWhileRecording : text::damageFound); },
                    {isCopyWaiting ? &text::startNewHistoryNow : &text::startNewHistory, {}, [this] { startNewHistory(); }});
}

void MainWindow::reportReadFailure(Reading what, StoreError error, const std::function<void()>& again)
{
    if (error == StoreError::Damaged) {
        readingWorks(what); // trying again would not help
        reportDamage();
        return;
    }
    m_readFailures[what] = {error, again};
    showReadFailure();
}

void MainWindow::showReadFailure()
{
    if (m_readFailures.empty()) {
        m_notices->hide(Notices::Kind::ReadFailed);
        return;
    }
    const ReadFailure& failure = m_readFailures.begin()->second;
    m_notices->show(Notices::Kind::ReadFailed, [this, error = failure.error] { return m_wording(text::readFailed, m_wording(reasonOf(error))); },
                    {&text::tryAgain, {}, failure.again});
}

void MainWindow::readingWorks(Reading what)
{
    if (m_readFailures.erase(what) > 0)
        showReadFailure();
}

void MainWindow::showFresh()
{
    if (!isVisible()) {
        m_icons.refresh();
        if (m_state == State::Failed)
            openHistory();
        clearInput();
        inputChanged(0); // reads the list again also if nothing had been set
        m_search->setFocus();
        showHint();
    }
    setWindowState(windowState() & ~Qt::WindowMinimized);
    show();
    if (!m_bring || !m_bring()) {
        raise();
        activateWindow();
    }
    showPasting();
    showLargeSize();
}

void MainWindow::showWith(const QString& words)
{
    showFresh();
    if (m_search->text() != words || m_filters->filters() != Filters()) {
        m_filters->clear();
        m_search->setText(words);
        inputChanged(0);
    }
    m_search->setFocus();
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
    m_waitingCopy.reset();
    m_isOutdated = true;
    m_searchDelay.start(delayMs);
}

void MainWindow::startSearch()
{
    m_searchDelay.stop();
    if (m_state != State::Open)
        return; // starts when the history is open
    ++m_searchNumber;
    askForList({});
}

void MainWindow::readAgain(const std::optional<EntrySummary>& wanted)
{
    if (m_state != State::Open || m_searchDelay.isActive())
        return; // a new list comes anyway
    const EntrySummary* entry = selected();
    // One that is on its way may be from before the reason for reading again.
    askForList(wanted ? wanted : m_isOutdated || !entry ? m_keep : std::optional(*entry));
}

void MainWindow::askForList(const std::optional<EntrySummary>& keep, HistoryService::Sender sender)
{
    m_isForNews = sender == HistoryService::Sender::Recorder;
    m_hasNews = false; // it holds them
    m_areNewsAsked = false; // the service drops them
    m_isOutdated = true;
    m_keep = keep;
    ++m_listNumber;
    m_isListAsked = true;
    m_isListFailed = false;
    m_isLoading = false; // the service drops it
    m_isSlow = false;
    m_searchingNotice.start();
    m_applied = queryFor(m_search->text(), m_filters->filters(), m_list->today());
    std::optional<qint64> downTo = keep && !keep->pinned ? std::optional(keep->position) : std::nullopt;
    if (m_isForNews && keep) { // what is in view must be there again, also if the user has scrolled on from the selected entry
        for (const int row : m_view->rowsInView()) {
            const EntrySummary& entry = m_list->at(row);
            if (!entry.pinned && (!downTo || entry.position < *downTo))
                downTo = entry.position;
        }
    }
    m_service.list(m_applied, {}, this, [this](const Result<ListPage>& page) {
        m_isListAsked = false;
        m_searchingNotice.stop();
        m_isSlow = false;
        if (m_searchDelay.isActive())
            return; // the user has gone on typing; the next result is the one that is wanted
        m_counts.reset(); // those of the earlier list
        showCounts();
        m_isListFailed = !page;
        if (!page) {
            m_waitingCopy.reset();
            // What is readable of a damaged history can be used; another attempt would find the same.
            m_isOutdated = page.error() != StoreError::Damaged;
            reportReadFailure(Reading::List, page.error(), [this] { askForList(m_keep); });
            showPage();
            return;
        }
        readingWorks(Reading::List);
        m_shown = m_applied;
        takePage(page.value(), true);
    }, downTo, sender);
    refreshCounts(sender);
}

void MainWindow::entriesHidden()
{
    // A hidden window reads everything when it is shown, and a list that is about to be asked for is without them.
    if (m_state != State::Open || !isVisible() || m_searchDelay.isActive())
        return;
    const EntrySummary* entry = selected();
    using Sender = HistoryService::Sender;
    const bool isUserWaiting = m_isOutdated && !m_isForNews;
    askForList(m_isOutdated || !entry ? m_keep : std::optional(*entry), isUserWaiting ? Sender::User : Sender::Recorder);
}

void MainWindow::copySaved()
{
    m_hasNews = true;
    if (!m_newsPause.isActive())
        askForNews();
}

void MainWindow::askForNews()
{
    // A hidden window reads everything when it is shown, and a search that is about to start finds them too.
    if (!m_hasNews || m_areNewsAsked || m_state != State::Open || !isVisible() || m_isListAsked || m_searchDelay.isActive())
        return;
    m_newsPause.start();
    if (m_isListFailed) {
        askForList(m_keep, HistoryService::Sender::Recorder);
        return;
    }
    if (m_isOutdated)
        return; // the entry to select is still being looked for
    m_hasNews = false;
    m_areNewsAsked = true;
    m_service.news(m_shown, this, [this](const Result<News>& news) {
        m_areNewsAsked = false;
        if (m_isOutdated)
            return; // the user has gone on typing
        if (news && std::exchange(m_haveNewsFailed, false))
            readingWorks(Reading::List);
        if (news) {
            takeNews(news.value());
        } else {
            m_haveNewsFailed = true;
            reportReadFailure(Reading::List, news.error(), [this] { readAgain(); });
        }
        if (!m_newsPause.isActive())
            askForNews();
    });
}

void MainWindow::takeNews(const News& news)
{
    const QList<EntrySummary> entries = news.pinned + news.others;
    const EntrySummary* before = selected();
    const std::optional<EntrySummary> selection = before ? std::optional(*before) : std::nullopt;
    const Place place = this->place([&](const EntrySummary& entry) {
        return std::ranges::any_of(entries, [&](const EntrySummary& other) { return other.id == entry.id && other.position != entry.position; });
    });
    if (!m_list->takeNews(news)) {
        askForList(selection, HistoryService::Sender::Recorder);
        return;
    }
    copiedAgain(entries);
    m_view->doItemsLayout(); // also the rows whose heading has gone
    hold(place);
    if (!selection)
        select(m_list->firstToSelect());
    else if (selected() && selected()->position != selection->position)
        updatePreview(HistoryService::Sender::Recorder); // it was copied again, perhaps with other formatting
    showPage();
    m_counts = news.counts;
    showCounts();
}

void MainWindow::copiedAgain(const QList<EntrySummary>& entries)
{
    bool isAny = false;
    for (qsizetype i = m_offer.entries.size() - 1; i >= 0; --i) {
        if (std::ranges::find(entries, m_offer.entries[i].id, &EntrySummary::id) != entries.end()) {
            m_offer.entries.removeAt(i);
            m_offer.deletions.removeAt(i);
            isAny = true;
        }
    }
    if (isAny)
        showOffer();
}

MainWindow::Place MainWindow::place(const std::function<bool(const EntrySummary&)>& isLeaving) const
{
    const QScrollBar* bar = m_view->verticalScrollBar();
    Place place{bar->value() == bar->minimum(), bar->value()};
    for (int row = m_view->indexAt({m_view->viewport()->width() / 2, 0}).row(); row >= 0 && row < m_list->rowCount(); ++row) {
        const EntrySummary& entry = m_list->at(row);
        if (!isLeaving || !isLeaving(entry)) {
            place.id = entry.id;
            place.bottom = m_view->visualRect(m_list->index(row)).bottom(); // its top changes with the heading
            break;
        }
    }
    return place;
}

void MainWindow::hold(const Place& place)
{
    QScrollBar* bar = m_view->verticalScrollBar();
    const int row = place.isTop ? -1 : m_list->rowOf(place.id);
    bar->setValue(row < 0 ? place.scrolled : bar->value() + m_view->visualRect(m_list->index(row)).bottom() - place.bottom);
}

void MainWindow::takePage(const ListPage& page, bool isFirst)
{
    const std::optional<Choice> waitingCopy = m_waitingCopy;
    const int scrolled = m_view->verticalScrollBar()->value();
    const auto isGone = [&](const EntrySummary& entry) {
        const QList<EntrySummary>& group = entry.pinned ? page.pinned : page.others;
        return std::ranges::find(group, entry.id, &EntrySummary::id) == group.end();
    };
    const std::optional<Place> held = isFirst && m_isForNews && m_keep ? std::optional(place(isGone)) : std::nullopt;
    if (isFirst) {
        m_list->setWords(m_shown.words);
        m_list->reset(page);
        m_view->scrollToTop();
        if (m_keep) {
            m_view->doItemsLayout();
            m_view->verticalScrollBar()->setValue(scrolled);
        }
        m_mustSelect = true;
        copiedAgain(page.pinned + page.others);
    } else {
        m_list->append(page);
    }
    if (m_mustSelect && (m_keep || m_list->hasOthers() || !m_list->next())) {
        m_mustSelect = false;
        select(m_keep ? m_list->rowAt(*m_keep) : m_list->firstToSelect());
        m_keep.reset();
        if (held)
            hold(*held);
        if (!m_searchDelay.isActive())
            m_isOutdated = false;
        showPage();
        if (waitingCopy && !m_isOutdated)
            copy(*waitingCopy);
    } else {
        m_waitingCopy = waitingCopy;
    }
    if (m_mustSelect || (m_list->next() && !m_list->next()->pinnedDone))
        loadMore();
    if (!m_newsPause.isActive())
        askForNews(); // saved while the list was on its way
}

void MainWindow::loadMore()
{
    if (m_isLoading || m_isListAsked || !m_list->next())
        return;
    m_isLoading = true;
    m_service.list(m_shown, *m_list->next(), this, [this](const Result<ListPage>& page) {
        m_isLoading = false;
        if (page) {
            if (!m_isListFailed)
                readingWorks(Reading::List);
            takePage(page.value(), false);
        } else if (!m_isListFailed) { // else that is reported already, and more important
            reportReadFailure(Reading::List, page.error(), [this] { loadMore(); });
        }
    });
}

void MainWindow::showRowContents()
{
    QList<EntrySummary> entries;
    for (const int row : m_view->rowsInView())
        entries << m_list->at(row);
    m_contents.show(entries, (m_delegate->pictureSize() * m_view->devicePixelRatioF()).toSize());
}

void MainWindow::refreshCounts(HistoryService::Sender sender)
{
    m_service.count(m_applied, this, [this](const Result<Counts>& counts) {
        if (counts && m_isListFailed)
            return; // nobody would know what it belongs to
        if (!counts && counts.error() == StoreError::Damaged)
            reportDamage();
        m_counts = counts ? std::optional(counts.value()) : std::nullopt;
        showCounts();
    }, sender);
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
    fitStatus();
}

void MainWindow::showPage()
{
    if (m_state == State::Failed) {
        m_message->setText(m_wording.notOpened(m_openingFailure, m_service.path()));
        m_messageButton->setLabel(m_wording(text::tryAgain));
        m_messageButton->setVisible(m_openingFailure != StoreError::NewerVersion && m_openingFailure != StoreError::NotClipHistory);
        m_pages->setCurrentIndex(1);
        return;
    }
    const bool isEmpty = m_list->rowCount() == 0;
    const bool isLimited = !m_search->text().isEmpty() || m_filters->filters() != Filters();
    m_message->setText(m_wording(isLimited ? text::nothingFound : text::emptyHistory));
    m_messageButton->setLabel(m_wording(text::clearAll));
    m_messageButton->setVisible(isLimited);
    m_pages->setCurrentIndex(isEmpty && !m_isListFailed ? 1 : 0); // after a failure nobody knows whether it is empty
}

const EntrySummary* MainWindow::selected() const
{
    const QModelIndex current = m_view->currentIndex();
    return current.isValid() ? &m_list->at(current.row()) : nullptr;
}

void MainWindow::setPreviewShown(bool isShown)
{
    m_mustFocusFiles = false;
    if (m_isPreviewShown == isShown)
        return;
    m_isPreviewShown = isShown;
    m_isPreviewOutdated = true;
    if (!isShown) {
        if (const QWidget* focus = focusWidget(); focus && m_preview->isAncestorOf(focus))
            m_search->setFocus();
        dropPicture();
        m_shownFiles.reset();
        m_preview->clear();
    }
    m_preview->setVisible(isShown);
}

void MainWindow::turnPreview()
{
    setPreviewShown(!m_isPreviewShown);
    if (isUpToDate())
        updatePreview();
}

void MainWindow::updatePreview(HistoryService::Sender sender)
{
    m_previewDelay.stop();
    if (!isVisible()) { // it is read when the window is shown
        m_isPreviewOutdated = true;
        return;
    }
    const EntrySummary* entry = selected();
    if (!entry || entry->type != EntryType::Files)
        m_contents.select({}, {});
    if (!entry || entry->type != EntryType::Image)
        dropPicture();
    // The files of a hidden preview are read for their state, which the list shows too.
    if (!entry || (!m_isPreviewShown && entry->type != EntryType::Files)) {
        dropPicture();
        readingWorks(Reading::Preview); // nothing has to be read
        m_shownFiles.reset();
        m_preview->clear();
        m_isPreviewOutdated = false;
        return;
    }
    if (entry->type == EntryType::Image) {
        showPicture(*entry, sender);
        return;
    }
    m_service.read(entry->id, this, [this, id = entry->id](const Result<Entry>& read) {
        const EntrySummary* now = selected();
        if (!isVisible() || !now || now->id != id)
            return; // it was on its way when the window was closed or the selection changed
        if (!m_isPreviewShown && now->type != EntryType::Files)
            return;
        if (!read) {
            previewFailed(*now, read.error());
            return;
        }
        readingWorks(Reading::Preview);
        const EntrySummary& summary = read.value().summary;
        m_preview->show(read.value(), m_list->words(), m_list->today());
        m_shownFiles = summary.type == EntryType::Files ? std::optional(summary) : std::nullopt;
        m_contents.select(summary, read.value().files); // says at once what is known already
        m_isPreviewOutdated = false;
        if (std::exchange(m_mustFocusFiles, false) && m_shownFiles)
            m_preview->focusFiles();
    }, sender);
}

void MainWindow::showFileStates()
{
    // None if the entry was copied again; then it is being read again.
    if (const RowFiles* files = m_contents.files(*m_shownFiles))
        m_preview->setFilesNow(files->now);
}

void MainWindow::previewFailed(const EntrySummary& entry, StoreError error)
{
    if (error == StoreError::NotFound) {
        readAgain();
        return;
    }
    m_shownFiles.reset();
    m_preview->showUnread(entry, m_list->today());
    m_isPreviewOutdated = false;
    reportReadFailure(Reading::Preview, error, [this] { updatePreview(); });
}

// The details are known at once; the picture follows. One that is there already stays when only the theme, the day or
// the time of the copy has changed.
void MainWindow::showPicture(const EntrySummary& entry, HistoryService::Sender sender)
{
    const Large large{entry.id, (QSizeF(screen()->size()) * devicePixelRatioF()).toSize()};
    const bool isNew = large != m_large;
    if (isNew)
        dropPicture();
    m_shownFiles.reset();
    m_preview->show({entry, {}, {}}, m_list->words(), m_list->today(), isNew);
    m_isPreviewOutdated = false;
    if (!isNew)
        return;
    m_large = large;
    m_service.read(entry.id, this, [this, large](const Result<Entry>& read) {
        const EntrySummary* now = selected();
        if (large != m_large || !now || now->id != large.id)
            return;
        if (!read) {
            m_large = {};
            previewFailed(*now, read.error());
            return;
        }
        readingWorks(Reading::Preview);
        m_pictures.read({large.id, pictureOf(read.value()), large.box, true}, this, [this](const QImage& picture) { m_preview->setPicture(picture); });
    }, sender);
}

void MainWindow::dropPicture()
{
    m_large = {};
    m_pictures.cancelAll(this);
    m_preview->dropPicture();
}

void MainWindow::savePicture()
{
    const EntrySummary* entry = selected();
    if (m_isOutdated || !entry || entry->type != EntryType::Image)
        return;
    m_service.copySource(entry->id, this, [this](const Result<Entry>& read) {
        if (!read) {
            reportFailure(text::pictureNotSaved, read.error());
            return;
        }
        const EntrySummary& summary = read.value().summary;
        const QByteArray data = pictureOf(read.value());
        const QString suffix = pictureExtension(data, summary.imageFormat);
        const QString moment = QDateTime::fromMSecsSinceEpoch(summary.lastCopiedMs).toString(QStringLiteral("yyyy-MM-dd HH-mm"));
        QString folder = m_saveFolder;
        if (folder.isEmpty() || !QFileInfo(folder).isDir())
            folder = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
        if (folder.isEmpty())
            folder = QDir::homePath();
        m_chooseFile(this, folder + u'/' + m_wording(text::pictureName, moment) + u'.' + suffix, suffix, [this, data](const QString& path) {
            const auto finish = [this, name = QFileInfo(path).fileName()](PictureSaver::Result result) {
                if (result == PictureSaver::Result::Saved) {
                    m_notices->hide(Notices::Kind::ChangeFailed);
                    m_notices->showFor(m_timings.failureNoticeMs, Notices::Kind::Saved, m_wording(text::pictureSaved, name));
                    return;
                }
                const Text& reason = result == PictureSaver::Result::NoAccess ? text::reasonNoFileAccess
                    : result == PictureSaver::Result::DiskFull               ? text::reasonDiskFull
                                                                             : text::reasonWriting;
                m_notices->hide(Notices::Kind::Saved);
                m_notices->showFor(m_timings.failureNoticeMs, Notices::Kind::ChangeFailed, m_wording(text::pictureNotSaved, m_wording(reason)));
            };
            if (path.isEmpty()) {
                finish(PictureSaver::Result::Failed); // a place that is not on this computer
                return;
            }
            m_saveFolder = QFileInfo(path).path();
            m_saver.save(path, data, finish);
        });
    });
}

void MainWindow::copyPaths()
{
    const EntrySummary* entry = selected();
    if (m_isOutdated || !entry || entry->type != EntryType::Files)
        return;
    m_service.copySource(entry->id, this, [this](const Result<Entry>& read) {
        if (!read) {
            reportFailure(text::copyFailed, read.error());
            return;
        }
        QApplication::clipboard()->setMimeData(pathsDataOf(read.value()).release());
        m_notices->hide(Notices::Kind::ChangeFailed);
        showSaid();
    });
}

void MainWindow::act(void (FileActions::*action)(const FileDetails&, FileActions::Callback))
{
    if (const std::optional<FileDetails> file = m_preview->chosenFile())
        act(action, *file);
}

void MainWindow::actOnOnly(void (FileActions::*action)(const FileDetails&, FileActions::Callback), qint64 id)
{
    m_service.copySource(id, this, [this, action](const Result<Entry>& read) {
        if (!isVisible())
            return; // closed meanwhile
        if (!read)
            reportFailure(text::readFailed, read.error());
        else if (read.value().files.size() == 1)
            act(action, read.value().files.constFirst());
    });
}

void MainWindow::act(void (FileActions::*action)(const FileDetails&, FileActions::Callback), const FileDetails& file)
{
    if (m_actions.isBusy())
        return;
    m_preview->setWaiting(true);
    (m_actions.*action)(file, [this, file](FileActions::Outcome outcome) {
        m_preview->setWaiting(false);
        acted(file, outcome);
    });
}

void MainWindow::acted(const FileDetails& file, FileActions::Outcome outcome)
{
    const auto reason = [&]() -> const Text* {
        switch (outcome) {
        case FileActions::Outcome::Done: break;
        case FileActions::Outcome::Program: return &text::refusedProgram;
        case FileActions::Outcome::UnknownType: return &text::refusedUnknown;
        case FileActions::Outcome::Elsewhere: return &text::refusedElsewhere;
        case FileActions::Outcome::NoAnswer: return &text::noFileAnswer;
        case FileActions::Outcome::FileNotFound: return file.isFolder.value_or(false) ? &text::stateFolderNotFound : &text::stateNotFound;
        case FileActions::Outcome::FolderNotFound: return &text::stateFolderNotFound;
        case FileActions::Outcome::NoXdgOpen: return &text::noXdgOpen;
        case FileActions::Outcome::NoFileManager: return &text::noFileManager;
        }
        return nullptr;
    }();
    if (!reason) {
        m_notices->hide(Notices::Kind::ChangeFailed);
        return;
    }
    m_notices->showFor(m_timings.failureNoticeMs, Notices::Kind::ChangeFailed, m_wording(*reason));
    if (outcome == FileActions::Outcome::FileNotFound)
        m_contents.checkAgain(); // the preview shall say so too
}

void MainWindow::copy(const Choice& choice)
{
    if (m_state == State::Failed || isPastingHere())
        return;
    if (m_isOutdated) {
        m_waitingCopy = choice;
        if (m_searchDelay.isActive())
            startSearch();
        else if (m_isListFailed)
            askForList(m_keep);
        return;
    }
    m_waitingCopy.reset();
    const EntrySummary* entry = selected();
    if (!entry)
        return;
    ++m_choice;
    m_isLastNotTaken = false;
    m_pasting = Pasting::No;
    if (m_paste)
        m_paste->takeOver(); // the one before must not paste this entry
    // Another window may have taken the keyboard while the list was on its way.
    if (const auto into = choice.pastes && isActiveWindow() ? target() : std::nullopt) {
        m_pasting = Pasting::Choosing;
        m_isCopied = false;
        m_pasteRun = m_paste->begin({*into, entry->type, into->keys}, [this] { return m_held.isEmpty(); });
    }
    ++m_copying;
    copyEntry(m_service, entry->id, choice.form, this, [this, number = m_choice](const CopyOutcome& outcome) {
        --m_copying;
        copied(number, outcome);
    });
}

void MainWindow::copied(quint64 number, const CopyOutcome& outcome)
{
    const bool isPasting = isPastingHere() && number == m_choice;
    if (outcome.result != CopyOutcome::Result::Copied) {
        if (isPasting) {
            m_paste->end();
            m_pasting = Pasting::No;
        }
        if (outcome.result == CopyOutcome::Result::NotRead)
            reportFailure(text::copyFailed, outcome.error);
        else
            m_notices->showFor(m_timings.failureNoticeMs, Notices::Kind::ChangeFailed, copyFailure(outcome, m_wording));
        return;
    }
    m_notices->hide(Notices::Kind::ChangeFailed);
    if (isPasting) {
        m_isCopied = true;
        if (const OfferedEntry* entry = OfferedEntry::current())
            connect(entry, &OfferedEntry::asked, m_paste, &Paste::requested, Qt::DirectConnection);
        if (m_pasting == Pasting::Choosing)
            m_paste->copied();
        else
            closeIfDone();
        return;
    }
    // As far as it is known already; copying does not wait for a disk.
    const EntrySummary& summary = outcome.entry;
    const RowFiles* files = summary.type == EntryType::Files ? m_contents.files(summary) : nullptr;
    const int missing = files ? files->count(FileState::NotFound) : 0;
    showSaid(missing == 0               ? QString()
                 : summary.fileCount == 1 ? m_wording(text::copiedNotFound)
                                          : m_wording(text::copiedSomeNotFound, m_wording.number(missing)));
}

void MainWindow::closeForPaste()
{
    if (m_pasting != Pasting::Choosing || m_paste->run() != m_pasteRun)
        return;
    if (!isActiveWindow() || m_desktop->active()) { // the desktop may know it earlier
        dropPaste();
        return;
    }
    m_pasting = Pasting::Sent;
    close();
}

void MainWindow::pasteFinished(Outcome outcome)
{
    m_isLastNotTaken = false;
    if (m_pasting == Pasting::No || m_paste->run() != m_pasteRun)
        return; // it was begun by somebody else
    const QString words = pasteWords(outcome, m_paste->request().type, m_paste->request().keys, m_wording);
    if (m_pasting == Pasting::Choosing) {
        m_pasting = Pasting::Ending;
        m_closingWords = words;
        m_keySilence.start();
        closeIfDone();
        return;
    }
    m_pasting = Pasting::No;
    if (!words.isEmpty()) {
        m_notification.show(words);
        m_isLastNotTaken = outcome == Outcome::NotTaken;
    }
}

void MainWindow::dropPaste()
{
    m_paste->end();
    m_pasting = Pasting::No;
    if (m_isCopied) // else it is said when it is
        showSaid();
}

// A key that is still held would go on typing into the program below.
void MainWindow::closeIfDone()
{
    if (m_pasting != Pasting::Ending || !m_isCopied || !m_held.isEmpty())
        return;
    m_pasting = Pasting::No;
    close();
    m_notification.show(m_closingWords);
}

void MainWindow::showSaid(const QString& words)
{
    m_notices->showFor(m_timings.copiedNoticeMs, Notices::Kind::Copied, words.isEmpty() ? m_wording(text::copied) : words);
}

void MainWindow::selectNear(int row)
{
    if (m_list->rowCount() == 0 && m_list->next()) {
        readAgain(); // the rest is not loaded yet
        return;
    }
    select(std::min(row, m_list->rowCount() - 1));
    showPage();
}

// The window shows a change at once and takes it back if the store refuses it.
void MainWindow::changePin()
{
    const EntrySummary* entry = selected();
    if (m_isOutdated || !entry)
        return;
    const qint64 id = entry->id;
    const bool pinned = !entry->pinned;
    const auto apply = [this, id](bool pinned) {
        const int row = m_list->rowOf(id);
        if (row < 0)
            return;
        const bool wasSelected = m_view->currentIndex().row() == row;
        const bool isListed = m_list->setPinned(id, pinned, m_shown.pinnedOnly);
        if (wasSelected)
            selectNear(isListed ? m_list->rowOf(id) : row);
    };
    const EntrySummary before = *entry;
    apply(pinned);
    m_preview->setPinned(selected() && selected()->pinned);
    const bool wasLoading = m_isLoading;
    m_service.setPinned(id, pinned, this, [this, before, id, pinned, wasLoading, apply](const Result<void>& done) {
        if (!done) {
            if (m_list->rowOf(id) >= 0) {
                apply(before.pinned);
            } else if (!m_isOutdated && m_list->putBack(before)) { // it had left the list
                select(m_list->rowOf(id));
                showPage();
            }
            m_preview->setPinned(selected() && selected()->pinned);
            reportFailure(pinned ? text::pinFailed : text::unpinFailed, done.error());
            return;
        }
        m_notices->hide(Notices::Kind::ChangeFailed);
        if (wasLoading)
            readAgain(); // the page that was on its way may miss the entry
        else if (m_shown.pinnedOnly)
            refreshCounts();
    });
}

void MainWindow::deleteEntry()
{
    const EntrySummary* current = selected();
    if (m_isOutdated || !current)
        return;
    const EntrySummary entry = *current;
    const int row = m_view->currentIndex().row();
    m_list->take(entry.id);
    m_contents.forget(entry.id);
    if (m_large.id == entry.id)
        dropPicture();
    m_undoTime.stop(); // it starts again with the last deletion
    if (m_offer.deletions.isEmpty() && m_offer.unconfirmed == 0) {
        m_offer = {};
        m_offer.list = m_listNumber;
        m_offer.search = m_searchNumber;
    }
    ++m_offer.unconfirmed;
    m_service.remove({entry.id}, this, [this, entry, offer = m_offerNumber](const Result<qint64>& deletion) {
        deletionDone(deletion, entry, offer);
    });
    selectNear(row);
}

void MainWindow::deletionDone(const Result<qint64>& deletion, const EntrySummary& entry, quint64 offer)
{
    if (offer != m_offerNumber) { // the window was closed meanwhile
        if (deletion && m_undoneOffers.contains(offer))
            m_service.restore({deletion.value()}, this, [](const Result<int>&) {});
        else if (deletion)
            m_service.erase({deletion.value()}, this, [](const Result<void>&) {});
        return;
    }
    --m_offer.unconfirmed;
    if (deletion) {
        m_offer.deletions << deletion.value();
        m_offer.entries << entry;
        m_notices->hide(Notices::Kind::ChangeFailed);
        refreshCounts();
    } else {
        if (!m_isOutdated && m_list->putBack(entry)) {
            select(m_list->rowOf(entry.id));
            showPage();
        }
        reportFailure(text::removeFailed, deletion.error());
    }
    showOffer();
    if (m_offer.isUndoWanted)
        undo();
}

void MainWindow::showOffer()
{
    const auto count = m_offer.deletions.size();
    if (count == 0) {
        m_notices->hide(Notices::Kind::UndoOffer);
        return;
    }
    m_notices->show(Notices::Kind::UndoOffer,
                    [this, count] { return count == 1 ? m_wording(text::entryDeleted) : m_wording(text::entriesDeleted, m_wording.number(count)); },
                    {&text::undo, QStringLiteral("Ctrl+Z"), [this] { undo(); }});
    if (m_offer.unconfirmed == 0)
        m_undoTime.start();
}

void MainWindow::undo()
{
    if (m_offer.unconfirmed > 0) {
        m_offer.isUndoWanted = true;
        return;
    }
    if (m_offer.deletions.isEmpty())
        return;
    m_undoTime.stop();
    const Offer offer = std::exchange(m_offer, {});
    ++m_offerNumber;
    m_notices->hide(Notices::Kind::UndoOffer);
    // A list that is asked for from now on has the entries again.
    const bool canPutBack = offer.list == m_listNumber && !m_isOutdated && !m_isLoading;
    m_service.restore(offer.deletions, this, [this, offer, canPutBack](const Result<int>& restored) {
        if (!restored) {
            // Offered again, together with what has been deleted meanwhile.
            m_offer.deletions = offer.deletions + m_offer.deletions;
            m_offer.entries = offer.entries + m_offer.entries;
            m_offer.list = offer.list;
            m_offer.search = offer.search;
            showOffer();
            reportFailure(text::restoreFailed, restored.error());
            return;
        }
        if (restored.value() < offer.deletions.size())
            reportFailure(text::restoreFailed, StoreError::NotFound); // reads the list again
        else if (canPutBack && !m_isOutdated) {
            for (const EntrySummary& entry : offer.entries)
                m_list->putBack(entry);
            if (const int row = m_list->rowOf(offer.entries.last().id); row >= 0)
                select(row);
            showPage();
            refreshCounts();
        } else {
            readAgain(offer.search == m_searchNumber ? std::optional(offer.entries.last()) : std::nullopt);
        }
    });
}

void MainWindow::endOffer()
{
    m_undoTime.stop();
    const Offer offer = std::exchange(m_offer, {});
    if (offer.isUndoWanted)
        m_undoneOffers.insert(m_offerNumber);
    ++m_offerNumber;
    m_notices->hide(Notices::Kind::UndoOffer);
    if (offer.deletions.isEmpty())
        return;
    if (offer.isUndoWanted)
        m_service.restore(offer.deletions, this, [](const Result<int>&) {});
    else
        m_service.erase(offer.deletions, this, [](const Result<void>&) {}); // what fails is done at the next one or at opening
}

void MainWindow::reportFailure(const Text& sentence, StoreError error)
{
    m_notices->showFor(m_timings.failureNoticeMs, Notices::Kind::ChangeFailed, m_wording(sentence, m_wording(reasonOf(error))));
    if (error == StoreError::NotFound)
        readAgain();
    else if (error == StoreError::Damaged)
        reportDamage();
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
    if (isPastingHere()) {
        if (m_keySilence.isActive())
            m_keySilence.start();
        return true;
    }
    const Qt::KeyboardModifiers modifiers = event->modifiers() & ~Qt::KeypadModifier;
    const bool isInSearchText = origin == m_search, isInFiles = qobject_cast<FileList*>(origin);
    if (modifiers == Qt::NoModifier) {
        switch (event->key()) {
        case Qt::Key_Escape:
            clearInput();
            return true;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            if (!event->isAutoRepeat())
                choose(false);
            return true;
        case Qt::Key_F9:
            if (!event->isAutoRepeat())
                turnPreview();
            return true;
        case Qt::Key_Delete:
            if (isInSearchText && (m_search->hasSelectedText() || m_search->cursorPosition() < m_search->text().size()))
                return false; // it edits the text
            if (isInFiles)
                return true; // it would look as if the file were deleted
            if (!event->isAutoRepeat()) // a key held to empty the search text must not go on with the entries
                deleteEntry();
            return true;
        case Qt::Key_Up:
        case Qt::Key_Down:
        case Qt::Key_PageUp:
        case Qt::Key_PageDown: {
            if (origin == m_view || isInFiles || qobject_cast<PreviewView*>(origin))
                return false;
            if (m_isPassingKey)
                return true; // the list is at its end
            const QScopedValueRollback passing(m_isPassingKey, true);
            QKeyEvent copy(event->type(), event->key(), event->modifiers(), event->text(), event->isAutoRepeat());
            QApplication::sendEvent(m_view, &copy);
            return true;
        }
        default:
            break;
        }
    }
    if (modifiers == Qt::ShiftModifier && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)) {
        if (!event->isAutoRepeat())
            choose(true);
        return true;
    }
    // On Linux Qt makes a menu event only of the menu key.
    if (modifiers == Qt::ShiftModifier && event->key() == Qt::Key_F10 && (isInSearchText || origin == m_view)) {
        openEntryMenu({});
        return true;
    }
    if (modifiers != Qt::ControlModifier)
        return false;
    switch (event->key()) {
    case Qt::Key_F:
        m_search->setFocus();
        m_search->selectAll();
        return true;
    case Qt::Key_Comma:
        if (!event->isAutoRepeat())
            emit settingsWanted();
        return true;
    case Qt::Key_P:
        if (!event->isAutoRepeat())
            changePin();
        return true;
    case Qt::Key_C:
        if (isInSearchText && m_search->hasSelectedText())
            return false;
        if (m_preview->copySelection())
            showSaid();
        else if (!event->isAutoRepeat())
            copy({});
        return true;
    case Qt::Key_Z:
        if (m_offer.deletions.isEmpty() && m_offer.unconfirmed == 0)
            return false; // then it is the text's own undo
        undo();
        return true;
    default:
        return false;
    }
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::KeyPress && handleKey(static_cast<QKeyEvent*>(event), watched))
        return true;
    if (event->type() == QEvent::ContextMenu && takeContextMenu(*static_cast<QContextMenuEvent*>(event), watched))
        return true;
    return QWidget::eventFilter(watched, event);
}

void MainWindow::fitStatus()
{
    const int room = width() - m_look.px(70) - m_recordingState->sizeHint().width() - m_status->sizeHint().width();
    const auto fits = [&] {
        m_hints->layout()->invalidate();
        return m_hints->sizeHint().width() <= room;
    };
    m_enter->parentWidget()->updateGeometry(); // else its size from before the last text counts
    for (QWidget* part : std::as_const(m_hintParts))
        part->show();
    for (QWidget* part : std::as_const(m_hintParts)) {
        if (fits())
            break;
        part->hide();
    }
    m_hints->setVisible(fits());
}

void MainWindow::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    fitStatus();
}

bool MainWindow::event(QEvent* event)
{
    const bool isHandled = QWidget::event(event);
    if (event->type() == QEvent::DevicePixelRatioChange && m_large.id != 0)
        updatePreview(); // the picture is needed in another size
    if (event->type() == QEvent::Show || event->type() == QEvent::DevicePixelRatioChange) {
        m_wasShown = true;
        setLeastSizes(); // there may be another title bar or another screen
    }
    return isHandled;
}

void MainWindow::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (event->type() != QEvent::ActivationChange)
        return;
    if (isActiveWindow())
        m_contents.checkAgain(); // much may have happened to the files meanwhile
    else if (isPastingHere()) // the user has gone to another window: Clip does not take the keyboard from it
        dropPaste();
}

void MainWindow::closeEvent(QCloseEvent* event)
{
    m_waitingCopy.reset();
    if (isPastingHere()) { // by the user
        m_paste->end();
        m_pasting = Pasting::No;
    }
    m_notices->hide(Notices::Kind::PasteRefused); // once is enough
    m_notices->hide(Notices::Kind::HotkeysReady);
    endOffer();
    m_actions.cancel();
    m_preview->setWaiting(false);
    m_contents.clear();
    m_previewDelay.stop();
    dropPicture();
    setPreviewShown(m_isPreviewChosen);
    if (m_entryMenu)
        m_entryMenu->close();
    m_isPreviewOutdated = true;
    event->accept();
    emit closed();
}

void MainWindow::keyPressEvent(QKeyEvent* event)
{
    if (!handleKey(event, this))
        QWidget::keyPressEvent(event);
}

} // namespace clip::app
