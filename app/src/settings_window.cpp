#include "settings_window.hpp"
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
    : m_sources(sources), m_retention(retention), m_icons(icons), m_scheme(scheme), m_wording(wording), m_clock(clock), m_look(scheme.isDark(), QApplication::font())
{
    setObjectName(QStringLiteral("settings"));
    setWindowTitle(m_wording(text::settingsTitle));
    setWindowIcon(programIcon());
    auto* rows = new QVBoxLayout(this);
    rows->setContentsMargins(0, 0, 0, 0);
    build();
    new FocusRing(this);
    connect(&m_scheme, &AppearanceSource::changed, this, &SettingsWindow::updateLook);
    updateLook();
    resize(m_look.px(1'000), m_look.px(640));
}

void SettingsWindow::build()
{
    const QWidget* focused = focusWidget();
    const QString focusedName = focused ? focused->objectName() : QString();
    delete m_contents;

    m_contents = new QWidget;
    auto* columns = new QHBoxLayout(m_contents);
    columns->setContentsMargins(0, 0, 0, 0);
    columns->setSpacing(0);
    auto* side = new Area(&Colours::side);
    side->setFixedWidth(m_look.px(250));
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
    addItem("privacyItem", Icon::Shield, text::privacyPage, SettingsPage::Privacy);
    items->addStretch();
    columns->addWidget(side);
    auto* line = new Area(&Colours::line);
    line->setFixedWidth(1);
    columns->addWidget(line);

    m_page = new QScrollArea;
    m_page->setObjectName(QStringLiteral("page"));
    m_page->setFrameShape(QFrame::NoFrame);
    m_page->setWidgetResizable(true);
    m_page->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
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
    else if (m_shown == SettingsPage::Privacy)
        page = new PrivacyPage(m_privacy, m_retention, m_sources.recording, m_icons, m_wording, m_look);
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
    m_look = Look(m_scheme.isDark(), QApplication::font());
    setMinimumSize(m_look.px(760), m_look.px(480));
    setFont(m_look.font(15));
    setPalette(paletteOf(m_look.colours()));
    setStyleSheet(styleSheetOf(m_look));
    applyLook(this, m_look);
}

void SettingsWindow::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    if (m_shown == SettingsPage::History)
        m_retention.largeSizeSeen();
}

void SettingsWindow::closeEvent(QCloseEvent* event)
{
    m_retention.forgetTroubles();
    m_privacy = {};
    event->accept();
    emit closed();
}

void SettingsWindow::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Escape && event->modifiers() == Qt::NoModifier)
        close();
    else
        QWidget::keyPressEvent(event);
}

} // namespace clip::app
