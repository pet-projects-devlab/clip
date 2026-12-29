#include "settings_window.hpp"
#include "appearance_page.hpp"
#include "history_page.hpp"

#include <QApplication>
#include <QBoxLayout>
#include <QCloseEvent>
#include <QKeyEvent>
#include <QScrollArea>
#include <QScrollBar>

namespace clip::app {

SettingsWindow::SettingsWindow(const GeneralPage::Sources& sources, Retention& retention, ProgramIcons& icons, AppearanceSource& scheme, const Wording& wording,
                               const Clock& clock)
    : m_sources(sources), m_retention(retention), m_icons(icons), m_scheme(scheme), m_wording(wording), m_clock(clock), m_look(scheme.look())
{
    setObjectName(QStringLiteral("settings"));
    setWindowIcon(programIcon());
    auto* rows = new QVBoxLayout(this);
    rows->setContentsMargins(0, 0, 0, 0);
    m_build.setSingleShot(true);
    connect(&m_build, &QTimer::timeout, this, &SettingsWindow::buildInPlace);
    build();
    m_wording.onChange(this, [this] { buildSoon(); });
    new FocusRing(this);
    connect(&m_scheme, &AppearanceSource::changed, this, &SettingsWindow::updateLook);
    updateLook();
    resize(leastWindowSize(m_look, 1'000, 640, roomFor(*this)));
}

void SettingsWindow::buildSoon()
{
    if (m_build.isActive())
        return;
    // Until then nothing is drawn that is half the old and half the new, and the old page may lose its place.
    m_scrolled = m_page->verticalScrollBar()->value();
    setUpdatesEnabled(false);
    m_build.start(0);
}

void SettingsWindow::buildInPlace()
{
    build();
    m_contents->layout()->activate();
    layout()->activate();
    QWidget* const page = m_page->widget();
    page->resize(m_page->viewport()->width(), page->layout()->totalHeightForWidth(m_page->viewport()->width()));
    m_page->verticalScrollBar()->setValue(m_scrolled);
    if (QWidget* const focused = focusWidget(); focused && page->isAncestorOf(focused))
        m_page->ensureWidgetVisible(focused, 0, m_look.px(16));
    setUpdatesEnabled(true);
}

void SettingsWindow::build()
{
    const QWidget* focused = focusWidget();
    const QString focusedName = focused ? focused->objectName() : QString();
    delete m_contents;
    m_builtFor = m_scheme.chosen().textSize;
    setWindowTitle(m_wording(text::settingsTitle));

    m_contents = new QWidget;
    auto* columns = new QHBoxLayout(m_contents);
    columns->setContentsMargins(0, 0, 0, 0);
    columns->setSpacing(0);
    auto* side = new Area(&Colours::side);
    side->setFixedWidth(m_look.px(230) + 2 * m_look.px(10)); // of the items and their margins
    auto* items = new QVBoxLayout(side);
    items->setContentsMargins(m_look.px(10), m_look.px(14), m_look.px(10), m_look.px(14));
    m_items.clear();
    const auto addItem = [&](const char* name, Icon symbol, const Text& label, SettingsPage page) {
        auto* item = new Button(Button::Kind::Item, QString::fromLatin1(name));
        item->setSymbol(symbol);
        item->setLabel(m_wording(label));
        item->setWidth(230);
        item->setCheckable(true);
        connect(item, &Button::clicked, this, [this, page] { showPage(page); });
        items->addWidget(item);
        m_items << std::pair(item, page);
    };
    addItem("generalItem", Icon::Home, text::generalPage, SettingsPage::General);
    addItem("historyItem", Icon::Database, text::historyPage, SettingsPage::History);
    addItem("hotkeysItem", Icon::Key, text::hotkeysPage, SettingsPage::Hotkeys);
    addItem("privacyItem", Icon::Shield, text::privacyPage, SettingsPage::Privacy);
    addItem("appearanceItem", Icon::Brush, text::appearancePage, SettingsPage::Appearance);
    items->addStretch();
    columns->addWidget(side);
    auto* line = new Area(&Colours::line);
    line->setFixedWidth(1);
    columns->addWidget(line);

    m_page = new QScrollArea;
    m_page->setObjectName(QStringLiteral("page"));
    m_page->setFrameShape(QFrame::NoFrame);
    m_page->setWidgetResizable(true);
    m_page->setFocusPolicy(Qt::NoFocus);
    columns->addWidget(m_page, 1);
    fillPage();
    layout()->addWidget(m_contents);
    applyLook(m_contents, m_look);
    m_contents->show(); // the layout would do it later, and what is hidden cannot take the focus

    QWidget* again = focusedName.isEmpty() ? nullptr : findChild<QWidget*>(focusedName);
    for (const auto& [item, page] : std::as_const(m_items)) {
        if (!again && page == m_shown)
            again = item;
    }
    again->setFocus();
}

void SettingsWindow::fillPage()
{
    for (const auto& [item, page] : std::as_const(m_items))
        item->setChecked(page == m_shown);
    QWidget* page = nullptr;
    if (m_shown == SettingsPage::General)
        page = new GeneralPage(m_sources, m_wording, m_look);
    else if (m_shown == SettingsPage::Hotkeys)
        page = new HotkeysPage(m_hotkeys, m_sources.hotkeys, m_sources.settings, m_wording, m_look);
    else if (m_shown == SettingsPage::Privacy)
        page = new PrivacyPage(m_privacy, m_retention, m_sources.recording, m_icons, m_wording, m_look);
    else if (m_shown == SettingsPage::Appearance)
        page = new AppearancePage(m_sources.settings, m_wording, m_look);
    else
        page = new HistoryPage(m_retention, m_wording, m_clock, m_look);
    applyLook(page, m_look);
    if (QWidget* const before = m_page->takeWidget())
        before->deleteLater(); // it may be the one that asks for another page
    m_page->setWidget(page);
    page->show(); // a scroll area that is visible already does not
    m_page->verticalScrollBar()->setValue(0);
}

void SettingsWindow::showPage(SettingsPage page)
{
    if (page != m_shown) {
        m_shown = page;
        m_scrolled = 0; // it may be about to be built anew
        fillPage();
        for (const auto& [item, its] : std::as_const(m_items)) {
            if (its == page)
                item->setFocus();
        }
        if (isVisible() && page == SettingsPage::History)
            m_retention.largeSizeSeen();
    }
    for (const auto& [item, its] : std::as_const(m_items))
        item->setChecked(its == m_shown); // a click on the present one would take it away
}

void SettingsWindow::updateLook()
{
    if (m_builtFor != m_scheme.chosen().textSize)
        buildSoon(); // its measures are of the old size
    m_look = m_scheme.look();
    setMinimumSize(leastWindowSize(m_look, 760, 480, roomFor(*this)));
    setFont(m_look.font(15));
    setPalette(paletteOf(m_look.colours()));
    setStyleSheet(styleSheetOf(m_look));
    applyLook(this, m_look);
}

void SettingsWindow::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    setMinimumSize(leastWindowSize(m_look, 760, 480, roomFor(*this))); // now the title bar is known
    if (m_shown == SettingsPage::History)
        m_retention.largeSizeSeen();
}

void SettingsWindow::closeEvent(QCloseEvent* event)
{
    m_retention.forgetTroubles();
    m_privacy = {};
    m_hotkeys = {};
    event->accept();
    emit closed();
}

namespace {

QString helpFor(SettingsPage page)
{
    switch (page) {
    case SettingsPage::General: return QStringLiteral("paste");
    case SettingsPage::History: return QStringLiteral("storage");
    case SettingsPage::Hotkeys: return QStringLiteral("keys");
    case SettingsPage::Privacy: return QStringLiteral("passwords");
    case SettingsPage::Appearance: return QStringLiteral("start");
    }
    return {};
}

} // namespace

void SettingsWindow::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Escape && event->modifiers() == Qt::NoModifier)
        close();
    else if (event->key() == Qt::Key_F1 && event->modifiers() == Qt::NoModifier && !event->isAutoRepeat())
        emit helpWanted(helpFor(m_shown));
    else
        QWidget::keyPressEvent(event);
}

} // namespace clip::app
