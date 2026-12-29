#include "quick_window.hpp"
#include "entry_copy.hpp"
#include "held_keys.hpp"
#include "offered_entry.hpp"
#include "program_icons.hpp"

#include <QApplication>
#include <QBoxLayout>
#include <QCloseEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QSignalBlocker>

#include <algorithm>
#include <cmath>
#include <utility>

namespace clip::app {

namespace {

constexpr int mostRows = 12;
constexpr int shadowWidth = 16;
constexpr int keyRows = 10; // Alt+1 to Alt+9 and Alt+0

// Where no layout has Latin letters, the key has another sign, and its place counts.
bool isKeyC(const QKeyEvent& event)
{
    const bool isOtherLetter = event.key() > 0xff && event.key() < Qt::Key_Escape;
    return event.key() == Qt::Key_C || (isOtherLetter && event.nativeScanCode() == 54);
}

} // namespace

int visibleRows(int screenHeight, int rowHeight, int others)
{
    return std::clamp(static_cast<int>(std::floor((0.9 * screenHeight - others) / rowHeight)), 1, mostRows);
}

QuickWindow::QuickWindow(HistoryService& service, AppearanceSource& scheme, const Wording& wording, const Clock& clock, PictureReader& pictures,
                         FileChecker& files, ProgramIcons& icons, int entries, const Timings& timings)
    : m_service(service), m_scheme(scheme), m_wording(wording), m_timings(timings), m_look(scheme.look()),
      m_icons(icons), m_contents(service, pictures, files), m_list(new EntryList(wording, clock, EntryList::Order::Quick, entries, this)),
      m_delegate(new EntryDelegate(m_look, this)), m_place(*this)
{
    setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
    setAttribute(Qt::WA_TranslucentBackground);
    setWindowTitle(m_wording(text::quickTitle));
    setWindowIcon(programIcon());
    m_list->setContents(m_contents);
    m_delegate->setIcons(m_icons);
    // The rows are always as high as if they had everything, so that as many of them are in view.
    const bool hasDetails = scheme.chosen().hasRowDetails;
    m_delegate->setStyle({.density = Density::Compact, .hasKeys = true, .hasDetails = hasDetails, .isEven = true});
    m_list->setHasDetails(hasDetails);
    build();

    m_searchDelay.setSingleShot(true);
    m_searchDelay.setInterval(m_timings.searchDelayMs);
    connect(&m_searchDelay, &QTimer::timeout, this, &QuickWindow::startSearch);
    m_keySilence.setSingleShot(true);
    m_keySilence.setInterval(m_timings.silentKeyMs);
    connect(&m_keySilence, &QTimer::timeout, this, [this] {
        if (!isAnyKeyDownOnX11(m_pressed))
            m_pressed.clear();
        closeIfDone();
    });
    m_searchingNotice.setSingleShot(true);
    m_searchingNotice.setInterval(m_timings.searchingNoticeMs);
    connect(&m_searchingNotice, &QTimer::timeout, this, [this] {
        m_isSlow = true;
        showNumber();
    });
    connect(&m_scheme, &AppearanceSource::changed, this, &QuickWindow::updateLook);
    connect(&m_service, &HistoryService::opened, this, &QuickWindow::opened);
    connect(&m_service, &HistoryService::entriesHidden, this, &QuickWindow::entriesHidden);
    connect(&m_icons, &ProgramIcons::changed, m_view->viewport(), qOverload<>(&QWidget::update));
    connect(&m_contents, &RowContents::changed, this, [this](qint64 id) {
        if (const int row = m_list->rowOf(id); row >= 0)
            m_view->update(m_list->index(row));
    });
    m_place.look();
    updateLook();
}

void QuickWindow::build()
{
    m_rows = new QVBoxLayout(this);
    m_rows->setSpacing(0);

    m_top = new QWidget;
    auto* top = new QVBoxLayout(m_top);
    m_field = new FieldFrame;
    top->addWidget(m_field);
    auto* columns = new QHBoxLayout(m_field);
    m_search = new QLineEdit;
    m_search->setObjectName(QStringLiteral("quickSearch"));
    m_search->setFrame(false);
    m_search->setMaxLength(1'000);
    m_search->setPlaceholderText(m_wording(text::typeToSearch));
    m_search->setAccessibleName(m_wording(text::typeToSearch));
    m_search->setContextMenuPolicy(Qt::NoContextMenu); // a menu would take the keyboard, and the window would close
    m_search->installEventFilter(this);
    m_field->setField(m_search);
    m_number = new Label(QStringLiteral("quickCount"), 13, &Colours::mute);
    columns->addWidget(new Symbol(Icon::Search, &Colours::ink));
    columns->addWidget(m_search, 1);
    columns->addWidget(m_number);
    connect(m_search, &QLineEdit::textChanged, this, &QuickWindow::inputChanged);
    m_rows->addWidget(m_top);

    m_area = new QWidget;
    m_view = new EntryView(m_area);
    m_view->setObjectName(QStringLiteral("quickList"));
    m_view->setAccessibleName(m_wording(text::keyWholeHistory));
    m_view->setModel(m_list);
    m_view->setItemDelegate(m_delegate);
    m_view->setFocusPolicy(Qt::NoFocus);
    m_view->viewport()->setFocusPolicy(Qt::NoFocus);
    m_view->viewport()->setAutoFillBackground(false); // the ground is that of the window
    m_view->setVerticalScrollMode(QAbstractItemView::ScrollPerItem);
    m_view->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    connect(m_view, &EntryView::rested, this, &QuickWindow::showRowContents);
    connect(m_view, &QAbstractItemView::pressed, this, [this] { m_isTouched = true; });
    connect(m_view, &QAbstractItemView::clicked, this, [this](const QModelIndex& index) {
        // Exactly the entry under the pointer, whatever list is on its way.
        choose(index.row(), QApplication::keyboardModifiers().testFlag(Qt::ShiftModifier));
    });
    // Its own scroll bar takes no room from the rows, so nothing moves when it goes.
    m_bar = new QScrollBar(Qt::Vertical, m_area);
    m_bar->setObjectName(QStringLiteral("quickScroll"));
    m_bar->setFocusPolicy(Qt::NoFocus);
    m_bar->hide();
    QScrollBar* real = m_view->verticalScrollBar();
    connect(real, &QScrollBar::rangeChanged, this, [this, real](int least, int most) {
        m_bar->setPageStep(real->pageStep());
        m_bar->setRange(least, most);
        m_bar->setVisible(most > least);
    });
    connect(m_bar, &QScrollBar::valueChanged, real, &QScrollBar::setValue);
    connect(real, &QScrollBar::valueChanged, this, [this](int value) {
        m_bar->setValue(value);
        m_isTouched = m_isTouched || value != 0;
        updateKeys();
    });
    m_message = new Label(QStringLiteral("quickMessage"), 16, &Colours::ink, QFont::DemiBold, m_area);
    m_message->setAlignment(Qt::AlignCenter);
    m_message->setWordWrap(true);
    m_message->hide();
    m_failure = new Label(QStringLiteral("quickFailure"), 13, &Colours::later, QFont::DemiBold, m_area);
    m_failure->setAlignment(Qt::AlignCenter);
    m_failure->setWordWrap(true);
    m_failure->hide();
    m_rows->addWidget(m_area);
    m_rows->addStretch();
    m_bottom = buildBottom();
    m_rows->addWidget(m_bottom);
}

QWidget* QuickWindow::buildBottom()
{
    auto* bottom = new QWidget; // its ground is drawn by the window, because of the round corners
    auto* columns = new QHBoxLayout(bottom);
    const auto hint = [&](const QString& key, const Text& meaning) {
        auto* part = new QWidget;
        auto* row = new QHBoxLayout(part);
        row->setContentsMargins(0, 0, 0, 0);
        row->addWidget(new KeyCap(key));
        auto* label = new Label({}, 13, &Colours::mute);
        label->setText(m_wording(meaning));
        row->addWidget(label);
        columns->addWidget(part);
        return std::pair(part, label);
    };
    const auto [copy, enter] = hint(QStringLiteral("Enter"), text::keyCopy);
    m_enter = enter;
    m_enter->setObjectName(QStringLiteral("quickEnter"));
    const auto [other, shiftEnter] = hint(QStringLiteral("Shift+Enter"), text::keyPlain);
    m_shiftEnter = shiftEnter;
    m_shiftEnter->setObjectName(QStringLiteral("quickShiftEnter"));
    const auto [copyKeys, copies] = hint(QStringLiteral("Ctrl+C"), text::keyCopy);
    copies->setObjectName(QStringLiteral("quickCopy"));
    m_copyHint = copyKeys;
    columns->addStretch();
    const auto [tab, history] = hint(QStringLiteral("Tab"), text::keyWholeHistory);
    m_tabHint = tab;
    m_tab = history;
    m_tab->setObjectName(QStringLiteral("quickTab"));
    m_hints = {other, copyKeys, copy};
    return bottom;
}

void QuickWindow::updateLook()
{
    m_look = m_scheme.look();
    const Colours& colours = m_look.colours();
    setFont(m_look.font(15));
    setStyleSheet(QStringLiteral(R"(
        QScrollBar { background: %1; border: none; border-radius: %3px; margin: 0; }
        QScrollBar::handle { background: %2; border-radius: %3px; min-height: %4px; }
        QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
        QScrollBar::add-page, QScrollBar::sub-page { background: none; }
        #quickFailure { background: %5; border-radius: %6px; }
    )").arg(colours.line.name(), colours.mute.name(), QString::number(m_look.px(6) / 2), QString::number(m_look.px(28)),
            colours.laterbg.name(), QString::number(m_look.px(8))));
    m_delegate->setLook(m_look);
    applyLook(this, m_look);
    layOut();
    update();
}

// The size stays the same from the opening to the closing, whatever the list holds.
void QuickWindow::layOut()
{
    const auto px = [this](double size) { return m_look.px(size); };
    const QSize screen = m_screenSize.value_or(m_place.screenSize());
    const int shadow = m_place.isTransparent() ? shadowWidth : 0;
    setContentsMargins(shadow, shadow, shadow, shadow);
    m_rows->setContentsMargins(1, 1, 1, 1);
    m_top->layout()->setContentsMargins(px(14) - 1, px(12), px(14) - 1, px(8));
    m_field->setFixedHeight(px(38));
    m_field->layout()->setContentsMargins(px(14), 2, px(14), 2);
    m_field->layout()->setSpacing(px(10));
    m_bottom->setFixedHeight(px(40));
    auto* columns = static_cast<QHBoxLayout*>(m_bottom->layout());
    const auto space = [&](double around, double between, double inside) {
        columns->setContentsMargins(px(around) - 1, 0, px(around) - 1, 0);
        for (QHBoxLayout* hint : m_bottom->findChildren<QHBoxLayout*>())
            hint->setSpacing(hint == columns ? px(between) : px(inside));
    };
    space(14, 10, 5);

    const int around = 2 * shadow;
    int width = std::min(px(580) + around, screen.width());
    const auto show = [](QWidget* hint, bool isShown = true) {
        hint->layout()->invalidate(); // else its size from before the last text counts
        hint->updateGeometry();
        hint->setVisible(isShown);
    };
    m_tab->setText(m_wording(text::keyWholeHistory));
    show(m_tabHint);
    for (QWidget* hint : m_hints)
        show(hint, hint != m_copyHint || pastes());
    const auto fits = [&] {
        columns->invalidate();
        return columns->sizeHint().width() <= width - around - 2;
    };
    if (!fits())
        space(14, 6, 5); // the longest words need it
    if (pastes() && !fits()) { // the way to the whole history gives way to the third choice
        m_tab->setText(m_wording(text::keyHistory));
        show(m_tabHint);
        if (!fits())
            space(8, 5, 4);
        if (!fits()) {
            m_tabHint->hide();
            space(14, 6, 5);
            if (!fits())
                space(8, 5, 4);
        }
    }
    if (const int missing = columns->sizeHint().width() - (width - around - 2); missing > 0 && missing <= px(20))
        width = std::min(width + missing, screen.width()); // in some sizes letters are a little wider than their share
    for (QWidget* hint : m_hints) {
        if (fits())
            break;
        hint->hide();
    }
    const int others = 2 + px(12) + px(38) + px(8) + px(8) + px(40) + around;
    const int list = visibleRows(screen.height(), m_delegate->rowHeight(), others) * m_delegate->rowHeight();
    m_area->setFixedHeight(list + px(8));
    setFixedSize(width, others + list);

    const int inner = width - around - 2;
    m_view->setGeometry(px(8) - 1, 0, inner - 2 * (px(8) - 1), list);
    m_bar->setGeometry(inner + 1 - px(4) - px(6), 0, px(6), list);
    m_bar->raise();
    m_message->setGeometry(px(24), 0, inner - 2 * px(24), list);
    const int row = m_delegate->rowHeight();
    m_failure->setGeometry(px(14) - 1, list - row, inner - 2 * (px(14) - 1), row);
}

void QuickWindow::paintEvent(QPaintEvent* event)
{
    const Colours& colours = m_look.colours();
    const QRectF panel = QRectF(contentsRect()).adjusted(0.5, 0.5, -0.5, -0.5);
    const double radius = m_place.isTransparent() ? m_look.px(12) : 0;
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    if (!contentsRect().contains(event->rect())) {
        painter.setPen(Qt::NoPen);
        for (int i = shadowWidth; i > 0; --i) { // the layers add up towards the panel
            painter.setBrush(QColor(0, 0, 0, 1 + (shadowWidth - i) / 3));
            painter.drawRoundedRect(panel.adjusted(-i, -i + 3, i, i).intersected(QRectF(rect())), radius + i, radius + i);
        }
    }
    QPainterPath shape;
    shape.addRoundedRect(panel, radius, radius);
    painter.fillPath(shape, colours.win);
    const QRect bottom = m_bottom->geometry();
    painter.save();
    painter.setClipRect(QRect(0, bottom.top(), width(), height()));
    painter.fillPath(shape, colours.side);
    painter.restore();
    painter.fillRect(QRect(contentsRect().left(), bottom.top(), contentsRect().width(), 1), colours.line);
    painter.setPen(QPen(colours.line, 1));
    painter.setBrush(Qt::NoBrush);
    painter.drawPath(shape);
}

void QuickWindow::pasteWith(PasteDesktop& desktop, Paste& paste)
{
    m_desktop = &desktop;
    m_paste = &paste;
    connect(m_paste, &Paste::closeWindow, this, &QuickWindow::closeForPaste);
    connect(m_paste, &Paste::finished, this, &QuickWindow::pasteFinished);
    connect(m_paste, &Paste::takenOver, this, &QuickWindow::pasteTakenOver);
    connect(m_paste, &Paste::takenLate, this, [this] {
        if (std::exchange(m_isLastNotTaken, false) && m_paste->run() == m_pasteRun)
            m_notification.withdraw();
    });
}

void QuickWindow::setChoosing(const Choosing& choosing)
{
    m_choosing = choosing;
    showKeys();
    layOut();
}

void QuickWindow::showKeys()
{
    const ChoiceWords words = choiceWords(m_choosing, pastes(), {}, m_wording);
    m_enter->setText(words.enter);
    m_shiftEnter->setText(words.shiftEnter);
}

void QuickWindow::open()
{
    if (isVisible() || m_isOpening)
        return;
    if (!m_desktop) {
        openOver(std::nullopt);
        return;
    }
    // Before this window takes the place of the program below.
    m_isOpening = true;
    m_desktop->askActive([that = QPointer(this), question = ++m_question](const std::optional<Target>& target) {
        if (that && question == that->m_question && std::exchange(that->m_isOpening, false))
            that->openOver(target);
    });
}

void QuickWindow::openOver(const std::optional<Target>& target)
{
    ++m_opening;
    m_target = target;
    showKeys();
    m_icons.refresh();
    m_isTouched = m_isBusy = m_isCopied = m_hasNews = m_wasActive = false;
    m_waiting.clear();
    m_pressed.clear();
    m_keySilence.stop();
    m_failure->hide();
    {
        const QSignalBlocker blocker(m_search);
        m_search->clear();
    }
    m_number->clear();
    showMessage();
    m_place.look();
    layOut();
    m_isOutdated = true;
    if (const auto& opening = m_service.lastOpening(); opening && !*opening) {
        m_isReopening = true;
        m_service.open(this, {}); // the answer comes by the signal
    } else if (opening) {
        askForList();
    } // else it is just being opened, and the signal follows
    updateKeys();
    m_search->setFocus();
    m_place.show(m_bring && m_bring());
}

void QuickWindow::dismiss()
{
    m_isOpening = false; // nothing is visible yet that could be closed
    close();
}

void QuickWindow::toggle()
{
    if (std::exchange(m_isOpening, false)) // called again before the desktop has answered
        return;
    if (!isVisible()) {
        open();
        return;
    }
    if (m_isBusy && m_pasting == m_choice && m_pasting != 0) { // the user does not want it any more
        m_paste->end();
        m_pasting = 0;
    }
    closeByItself();
}

// Not by the user's Esc. A choice whose list has not come yet cannot be carried out any more, and the user has to know.
void QuickWindow::closeByItself()
{
    const bool isChoiceLost = !m_waiting.isEmpty() && m_waiting.last().kind >= Action::ChooseSelected;
    if (m_isBusy && m_pasting != 0) {
        m_paste->windowClosed();
        m_isPasteGoingOn = true;
    }
    close();
    m_isPasteGoingOn = false;
    if (isChoiceLost)
        m_notification.show(m_wording(text::copyFailed, m_wording(text::reasonClosed)));
}

bool QuickWindow::event(QEvent* event)
{
    if (event->type() == QEvent::WindowActivate)
        m_wasActive = true;
    else if (event->type() == QEvent::WindowDeactivate && m_wasActive)
        QMetaObject::invokeMethod(this, [this, opening = m_opening] {
            if (opening == m_opening && !isActiveWindow()) // it may be open anew meanwhile
                closeByItself();
        }, Qt::QueuedConnection); // not in the middle of the change
    return QWidget::event(event);
}

// A choice that is still on its way goes on.
void QuickWindow::closeEvent(QCloseEvent* event)
{
    m_isOpening = false;
    if (isVisible()) {
        if (m_isBusy && m_pasting != 0 && !m_isPasteGoingOn) { // by Esc, for example
            m_paste->end();
            m_pasting = 0;
        }
        if (std::exchange(m_isCopied, false) && !m_isPasteGoingOn)
            m_notification.show(m_closingWords);
        m_service.drop(this);
        m_isListAsked = m_areNewsAsked = m_isReopening = m_isSlow = m_isBusy = false;
        m_isOutdated = true;
        m_searchDelay.stop();
        m_searchingNotice.stop();
        m_waiting.clear();
        dropContents();
        emit closed();
    }
    QWidget::closeEvent(event);
}

void QuickWindow::dropContents()
{
    m_matches.reset();
    m_list->reset({});
    m_contents.clear();
}

void QuickWindow::opened(const Result<Opening>& opening)
{
    m_isReopening = false;
    if (!isVisible())
        return;
    dropContents();
    if (!opening) {
        m_waiting.clear();
        m_isOutdated = true;
        showMessage(m_wording.notOpened(opening.error(), m_service.path()));
        updateKeys();
        return;
    }
    if (opening.value().damagedFile || opening.value().isEmptied)
        m_waiting.clear(); // the keys were meant for other entries
    startSearch();
}

void QuickWindow::inputChanged()
{
    m_waiting.clear();
    m_isOutdated = true;
    m_isTouched = true;
    updateKeys();
    m_searchDelay.start();
}

void QuickWindow::startSearch()
{
    m_searchDelay.stop();
    const auto& opening = m_service.lastOpening();
    if (opening && *opening)
        askForList();
}

void QuickWindow::askForList()
{
    m_isOutdated = m_isListAsked = true;
    m_hasNews = m_areNewsAsked = false; // the list holds them, and the service drops what is on its way
    m_isSlow = false;
    m_searchingNotice.start();
    updateKeys();
    m_words = m_search->text();
    Query query;
    query.words = m_words;
    m_service.list(query, {}, this, [this](const Result<ListPage>& page) {
        m_isListAsked = false;
        m_searchingNotice.stop();
        m_isSlow = false;
        if (m_searchDelay.isActive()) {
            showNumber();
            return; // the user has gone on typing
        }
        m_isOutdated = false;
        if (page) {
            takePage(page.value());
            return;
        }
        m_waiting.clear();
        dropContents();
        showNumber();
        showMessage(m_wording(text::readFailed, m_wording(reasonOf(page.error()))));
    });
}

void QuickWindow::takePage(const ListPage& page)
{
    m_list->setWords(m_words);
    m_list->reset(page);
    m_view->doItemsLayout();
    m_view->scrollToTop();
    select(m_list->firstToSelect());
    const int rows = m_list->rowCount();
    m_matches.reset();
    if (!m_words.trimmed().isEmpty()) {
        if (page.next)
            countMatches();
        else if (m_list->loaded() > rows)
            m_matches = m_list->loaded();
    }
    showNumber();
    showMessage(rows > 0 ? QString() : m_wording(m_search->text().isEmpty() ? text::emptyHistory : text::nothingFound));
    updateKeys();
    showRowContents();
    for (const Action& action : std::exchange(m_waiting, {}))
        act(action);
    askForNews(); // saved while the list was on its way
}

void QuickWindow::countMatches()
{
    Query query;
    query.words = m_words;
    m_service.count(query, this, [this](const Result<Counts>& counts) {
        if (counts && counts.value().found > m_list->rowCount())
            m_matches = counts.value().found;
        showNumber();
    });
}

void QuickWindow::copySaved()
{
    m_hasNews = true;
    askForNews();
}

void QuickWindow::entriesHidden()
{
    if (!isVisible() || m_isOutdated || m_isBusy)
        return; // a list that is still to come is without them
    // The rows stay usable meanwhile: a digit means the row that the user sees.
    m_hasNews = m_areNewsAsked = false; // the list holds them, and the service drops what is on its way
    Query query;
    query.words = m_words;
    m_service.list(query, {}, this, [this](const Result<ListPage>& page) {
        if (!page || m_isOutdated || m_isBusy)
            return;
        const int row = m_view->currentIndex().row(), above = row - firstInView();
        const bool isTouched = m_isTouched;
        const qint64 id = row >= 0 ? m_list->at(row).id : 0;
        takePage(page.value());
        if (!isTouched || m_list->rowCount() == 0)
            return;
        // What the user has chosen keeps its place, or its neighbour takes it.
        const int kept = m_list->rowOf(id);
        const int now = kept >= 0 ? kept : std::clamp(row, 0, m_list->rowCount() - 1);
        select(now);
        m_view->verticalScrollBar()->setValue(now - above);
        updateKeys();
        showRowContents();
    }, {}, HistoryService::Sender::Recorder);
}

void QuickWindow::askForNews()
{
    if (!m_hasNews || m_areNewsAsked || !isVisible() || m_isOutdated || m_isTouched || m_isBusy)
        return;
    m_hasNews = false;
    m_areNewsAsked = true;
    m_service.news({}, this, [this](const Result<News>& news) {
        m_areNewsAsked = false;
        if (!news || m_isTouched || m_isBusy || m_isOutdated)
            return;
        if (!m_list->takeNews(news.value())) {
            askForList();
            return;
        }
        m_view->doItemsLayout();
        select(0);
        showNumber();
        showMessage();
        updateKeys();
        showRowContents();
        askForNews();
    });
}

void QuickWindow::showNumber()
{
    const int rows = m_list->rowCount();
    if (m_isSlow)
        m_number->setText(m_wording(text::searching));
    else if (rows == 0)
        m_number->clear();
    else if (m_matches)
        m_number->setText(m_wording(text::someOf, m_wording.number(rows), m_wording.number(*m_matches)));
    else
        m_number->setText(m_wording.count(text::entries, rows));
}

void QuickWindow::showMessage(const QString& message)
{
    m_message->setText(message);
    m_message->setVisible(!message.isEmpty());
    m_view->setVisible(message.isEmpty());
}

void QuickWindow::select(int row)
{
    if (row >= 0 && row < m_list->rowCount())
        m_view->setCurrentIndex(m_list->index(row));
}

int QuickWindow::firstInView() const
{
    return std::max(0, m_view->indexAt({m_view->viewport()->width() / 2, 0}).row());
}

// The digits and the keys use the same numbers, and there are none while the rows are about to change.
void QuickWindow::updateKeys()
{
    m_delegate->setKeyRows(firstInView(), m_isOutdated || m_isBusy ? 0 : keyRows);
    m_view->viewport()->update();
}

void QuickWindow::showRowContents()
{
    if (!isVisible())
        return;
    QList<EntrySummary> entries;
    for (const int row : m_view->rowsInView())
        entries << m_list->at(row);
    m_contents.show(entries, (m_delegate->pictureSize() * m_view->devicePixelRatioF()).toSize());
}

std::optional<QuickWindow::Action> QuickWindow::actionOf(const QKeyEvent& event)
{
    const Qt::KeyboardModifiers modifiers = event.modifiers() & ~Qt::KeypadModifier;
    const bool withShift = modifiers.testFlag(Qt::ShiftModifier);
    if ((modifiers & ~Qt::ShiftModifier) == Qt::AltModifier) {
        // With Shift the key has another sign, so its place on the keyboard counts too.
        int digit = -1;
        if (event.key() >= Qt::Key_0 && event.key() <= Qt::Key_9)
            digit = event.key() - Qt::Key_0;
        else if (const quint32 code = event.nativeScanCode(); code >= 10 && code <= 19)
            digit = static_cast<int>(code - 9) % 10;
        if (digit >= 0)
            return Action{Action::ChooseByKey, (digit + 9) % 10, withShift};
    }
    if (modifiers == Qt::ControlModifier && isKeyC(event))
        return Action{Action::CopySelected};
    if ((modifiers & ~Qt::ShiftModifier) != Qt::NoModifier)
        return std::nullopt;
    switch (event.key()) {
    case Qt::Key_Up: return Action{Action::Up};
    case Qt::Key_Down: return Action{Action::Down};
    case Qt::Key_PageUp: return Action{Action::PageUp};
    case Qt::Key_PageDown: return Action{Action::PageDown};
    case Qt::Key_Return:
    case Qt::Key_Enter: return Action{Action::ChooseSelected, 0, withShift};
    default: return std::nullopt;
    }
}

bool QuickWindow::eventFilter(QObject* watched, QEvent* event)
{
    if (watched != m_search || (event->type() != QEvent::KeyPress && event->type() != QEvent::KeyRelease))
        return QWidget::eventFilter(watched, event);
    const auto& key = *static_cast<QKeyEvent*>(event);
    const quint32 place = placeOf(key);
    if (event->type() == QEvent::KeyRelease) {
        if (!key.isAutoRepeat() && !m_place.isStillDown(key.nativeScanCode())) {
            m_pressed.erase(place);
            closeIfDone();
        }
        return false;
    }
    if (m_keySilence.isActive())
        m_keySilence.start();
    if (!key.isAutoRepeat())
        m_pressed.insert(place);
    return handleKey(key);
}

// A key that is still held would go on typing into the program below.
void QuickWindow::closeIfDone()
{
    if (!m_isCopied || m_pasting != 0)
        return;
    if (m_pressed.empty())
        close();
    else if (!m_keySilence.isActive())
        m_keySilence.start(); // the release can have got lost
}

void QuickWindow::closeForPaste()
{
    if (m_pasting == 0 || m_pasting != m_choice || m_paste->run() != m_pasteRun || !isVisible())
        return;
    // The user may have gone to another window just now. It keeps the keyboard, and then the target cannot get the keys.
    const std::optional<Target> now = m_desktop->active();
    if ((m_wasActive && !isActiveWindow()) || (now && now->window != m_target->window))
        m_paste->windowClosed();
    m_isPasteGoingOn = true;
    close();
    m_isPasteGoingOn = false;
}

void QuickWindow::pasteTakenOver()
{
    if (m_pasting == 0 || m_paste->run() != m_pasteRun)
        return;
    m_pasting = 0; // the entry is only copied
    if (isVisible())
        closeIfDone();
}

void QuickWindow::pasteFinished(Outcome outcome)
{
    m_isLastNotTaken = false;
    if (m_pasting == 0 || m_paste->run() != m_pasteRun)
        return; // it was begun by somebody else
    const bool isStillOpen = isVisible() && m_isBusy && m_pasting == m_choice;
    m_pasting = 0;
    const QString words = pasteWords(outcome, m_paste->request().type, m_paste->request().keys, m_wording);
    if (isStillOpen) {
        m_closingWords = words;
        closeIfDone();
    } else if (!m_isPasteCopied) {
        m_closingWords = words; // said when it is
    } else if (!words.isEmpty()) {
        m_notification.show(words);
        m_isLastNotTaken = outcome == Outcome::NotTaken;
    }
}

// After a failure nothing is on its way, although the history may open by itself later.
bool QuickWindow::isListOnItsWay() const
{
    const auto& opening = m_service.lastOpening();
    if (!opening || m_isReopening)
        return true;
    return *opening && (m_isListAsked || m_searchDelay.isActive());
}

// Whether the search field gets nothing of the key.
bool QuickWindow::handleKey(const QKeyEvent& event)
{
    if (event.key() == Qt::Key_Escape) {
        close();
        return true;
    }
    if (m_isBusy)
        return true;
    switch (event.key()) {
    case Qt::Key_Shift:
    case Qt::Key_Control:
    case Qt::Key_Alt:
    case Qt::Key_AltGr:
    case Qt::Key_Meta:
        m_isTouched = true; // the row of the digit that follows must not move
        return false;
    case Qt::Key_Tab:
        emit historyWanted(m_search->text()); // first, because only the program with the keyboard may bring a window forward
        close();
        return true;
    case Qt::Key_Backtab:
        return true;
    default:
        break;
    }
    const std::optional<Action> action = actionOf(event);
    const bool isChoice = action && action->kind >= Action::ChooseSelected;
    if (isChoice && event.isAutoRepeat())
        return true;
    m_isTouched = true;
    m_failure->hide();
    if (!m_waiting.isEmpty() && m_waiting.last().kind >= Action::ChooseSelected)
        m_waiting.removeLast(); // the user has thought better of it
    if (!action)
        return false;
    if (action->kind == Action::CopySelected && m_search->hasSelectedText()) {
        m_search->copy();
        return true;
    }
    if (!m_isOutdated) {
        act(*action);
        return true;
    }
    if (!isListOnItsWay())
        return true;
    m_waiting << *action;
    if (isChoice && m_searchDelay.isActive())
        startSearch();
    return true;
}

void QuickWindow::act(const Action& action)
{
    const int rows = m_list->rowCount(), current = m_view->currentIndex().row();
    const int page = std::max(1, static_cast<int>(m_view->rowsInView().size()) - 1);
    const auto move = [&](int by) { select(std::clamp(current + by, 0, std::max(0, rows - 1))); };
    switch (action.kind) {
    case Action::Up: move(-1); break;
    case Action::Down: move(1); break;
    case Action::PageUp: move(-page); break;
    case Action::PageDown: move(page); break;
    case Action::ChooseSelected: choose(current, action.withShift); break;
    case Action::ChooseByKey:
        if (action.key < m_view->rowsInView().size())
            choose(firstInView() + action.key, action.withShift);
        break;
    case Action::CopySelected: choose(current, Form::Whole, false); break;
    }
}

void QuickWindow::choose(int row, Form form, bool isPasted)
{
    if (m_isBusy || row < 0 || row >= m_list->rowCount())
        return;
    m_isTouched = m_isBusy = true;
    m_waiting.clear();
    m_failure->hide();
    select(row);
    updateKeys();
    const EntrySummary& entry = m_list->at(row);
    const qint64 id = entry.id;
    ++m_choice;
    m_isLastNotTaken = false;
    m_closingWords = copiedWords(m_target, m_wording);
    m_pasting = 0;
    m_isPasteCopied = false;
    if (m_paste)
        m_paste->takeOver(); // the one before must not paste this entry
    if (m_paste && isPasted) {
        m_pasting = m_choice;
        m_pasteRun = m_paste->begin({*m_target, entry.type, m_target->keys}, [this] { return m_pressed.empty(); });
    }
    emit chosen(id, form != Form::Whole);
    ++m_copying;
    copyEntry(m_service, id, form, this, [this, choice = m_choice](const CopyOutcome& outcome) {
        --m_copying;
        copied(choice, outcome);
    });
}

bool QuickWindow::isAtWork() const
{
    return isVisible() || m_isOpening || m_copying > 0 || (m_pasting != 0 && m_paste->run() == m_pasteRun && m_paste->isBusy());
}

void QuickWindow::copied(quint64 choice, const CopyOutcome& outcome)
{
    const bool isCopied = outcome.result == CopyOutcome::Result::Copied;
    if (m_pasting != 0 && m_pasting == choice) {
        if (isCopied) {
            if (const OfferedEntry* entry = OfferedEntry::current())
                connect(entry, &OfferedEntry::asked, m_paste, &Paste::requested, Qt::DirectConnection);
            m_isCopied = m_isBusy;
            m_isPasteCopied = true;
            m_paste->copied();
            return;
        }
        m_paste->end();
        m_pasting = 0;
    }
    if (!m_isBusy || choice != m_choice) { // the window has been closed since
        m_notification.show(isCopied ? m_closingWords : copyFailure(outcome, m_wording));
        return;
    }
    if (isCopied) {
        m_isCopied = true;
        closeIfDone();
        return;
    }
    m_isBusy = false;
    m_failure->setText(copyFailure(outcome, m_wording));
    m_failure->show();
    m_failure->raise();
    updateKeys();
}

} // namespace clip::app
