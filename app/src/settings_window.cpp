#include "settings_window.hpp"
#include "history_page.hpp"

#include <QApplication>
#include <QBoxLayout>
#include <QCloseEvent>
#include <QKeyEvent>
#include <QScrollArea>

namespace clip::app {

SettingsWindow::SettingsWindow(Retention& retention, SchemeSource& scheme, const Wording& wording, const Clock& clock)
    : m_retention(retention), m_scheme(scheme), m_wording(wording), m_clock(clock), m_look(scheme.isDark(), QApplication::font())
{
    setObjectName(QStringLiteral("settings"));
    setWindowTitle(m_wording(text::settingsTitle));
    setWindowIcon(programIcon());
    auto* rows = new QVBoxLayout(this);
    rows->setContentsMargins(0, 0, 0, 0);
    build();
    new FocusRing(this);
    connect(&m_scheme, &SchemeSource::changed, this, &SettingsWindow::updateLook);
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
    auto* item = new Button(Button::Kind::Item, QStringLiteral("historyItem"));
    item->setSymbol(Icon::Database);
    item->setLabel(m_wording(text::historyPage));
    item->setWidth(230);
    item->setCheckable(true);
    item->setChecked(true);
    connect(item, &Button::clicked, item, [item] { item->setChecked(true); }); // it is the page that is shown
    items->addWidget(item);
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
    m_page->setWidget(new HistoryPage(m_retention, m_wording, m_clock, m_look));
    columns->addWidget(m_page, 1);
    layout()->addWidget(m_contents);
    applyLook(m_contents, m_look);
    m_contents->show(); // the layout would do it later, and what is hidden cannot take the focus

    QWidget* again = focusedName.isEmpty() ? nullptr : findChild<QWidget*>(focusedName);
    (again ? again : item)->setFocus();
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
    m_retention.largeSizeSeen();
}

void SettingsWindow::closeEvent(QCloseEvent* event)
{
    m_retention.forgetTroubles();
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
