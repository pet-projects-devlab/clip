#include "help_window.hpp"
#include "help_document.hpp"

#include <QApplication>
#include <QBoxLayout>
#include <QCloseEvent>
#include <QKeyEvent>
#include <QPainter>
#include <QScrollBar>
#include <QStyledItemDelegate>

namespace clip::app {

namespace {

constexpr int idRole = Qt::UserRole;

bool isPart(const QModelIndex& index) { return index.flags().testFlag(Qt::ItemIsSelectable); }

class HelpDelegate : public QStyledItemDelegate {
    Q_OBJECT
public:
    HelpDelegate(const Look& look, QObject* parent) : QStyledItemDelegate(parent), m_look(look) {}
    void setLook(const Look& look) { m_look = look; }

    // The width is what the text needs; the list does not get wider for it.
    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex& index) const override
    {
        const int text = QFontMetrics(fontOf(index)).horizontalAdvance(index.data().toString());
        return {text + m_look.px(12) + m_look.px(4), m_look.px(isPart(index) ? 32 : index.row() == 0 ? 28 : 36)};
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const Colours& colours = m_look.colours();
        const double radius = m_look.px(6);
        // Beside the list there is room for its scroll bar, so that nothing moves when it comes.
        const QRect area(option.rect.topLeft(), QSize(std::min(option.rect.width(), m_look.px(268)), option.rect.height()));
        if (option.state.testFlag(QStyle::State_Selected)) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(colours.accbg);
            painter->drawRoundedRect(area, radius, radius);
            if (option.widget && option.widget->hasFocus()) {
                painter->setPen(QPen(colours.acc, 2));
                painter->setBrush(Qt::NoBrush);
                painter->drawRoundedRect(QRectF(area).adjusted(1, 1, -1, -1), radius, radius);
            }
        }
        painter->setPen(isPart(index) ? colours.ink : colours.mute);
        painter->setFont(fontOf(index));
        QRect line = area.adjusted(m_look.px(12), 0, -m_look.px(4), 0);
        if (!isPart(index))
            line.setTop(line.bottom() - m_look.px(26));
        painter->drawText(line, Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, index.data().toString());
        painter->restore();
    }

private:
    QFont fontOf(const QModelIndex& index) const { return isPart(index) ? m_look.font(15) : m_look.font(13, QFont::DemiBold); }

    Look m_look;
};

} // namespace

HelpList::HelpList(QWidget* parent) : QListWidget(parent)
{
    setObjectName(QStringLiteral("parts"));
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollMode(ScrollPerPixel);
    setItemDelegate(new HelpDelegate(Look(false, QApplication::font()), this));
    connect(this, &QListWidget::currentItemChanged, this, [this](const QListWidgetItem* item) {
        if (item)
            emit chosenByUser(item->data(idRole).toString());
    });
}

void HelpList::show(const QList<HelpPart>& parts)
{
    const QSignalBlocker quiet(this);
    clear();
    QString group;
    for (const HelpPart& part : parts) {
        if (part.group != group) {
            group = part.group;
            auto* heading = new QListWidgetItem(group, this);
            heading->setFlags(Qt::NoItemFlags);
        }
        auto* item = new QListWidgetItem(part.title, this);
        item->setData(idRole, part.id);
    }
}

void HelpList::choose(const QString& id)
{
    const QSignalBlocker quiet(this);
    for (int row = 0; row < count(); ++row) {
        if (item(row)->data(idRole).toString() == id && isPart(indexFromItem(item(row)))) {
            setCurrentRow(row);
            scrollTo(currentIndex());
            return;
        }
    }
    setCurrentItem(nullptr);
}

QString HelpList::chosen() const { return currentItem() ? currentItem()->data(idRole).toString() : QString(); }

void HelpList::setLook(const Look& look)
{
    static_cast<HelpDelegate*>(itemDelegate())->setLook(look);
    QPalette colours = paletteOf(look.colours());
    colours.setColor(QPalette::Base, look.colours().side);
    setPalette(colours);
    viewport()->setPalette(colours); // under a style sheet it keeps its first one
    scheduleDelayedItemsLayout();
}

QModelIndex HelpList::moveCursor(CursorAction action, Qt::KeyboardModifiers modifiers)
{
    if (action != MoveHome)
        return QListWidget::moveCursor(action, modifiers);
    int row = 0;
    while (row < count() && !isPart(model()->index(row, 0))) // Qt stays where it is if the first row cannot be chosen
        ++row;
    return model()->index(row, 0);
}

void HelpList::scrollTo(const QModelIndex& index, ScrollHint hint)
{
    if (const QModelIndex above = index.siblingAtRow(index.row() - 1); above.isValid() && !isPart(above))
        QListWidget::scrollTo(above, hint);
    QListWidget::scrollTo(index, hint);
}

HelpWindow::HelpWindow(const HelpFacts& facts, AppearanceSource& scheme, const Wording& wording)
    : m_facts(facts), m_scheme(scheme), m_wording(wording), m_look(scheme.look()), m_list(new HelpList), m_text(new HelpView)
{
    setObjectName(QStringLiteral("help"));
    setWindowIcon(programIcon());
    auto* columns = new QHBoxLayout(this);
    columns->setContentsMargins(0, 0, 0, 0);
    columns->setSpacing(0);

    auto* side = new Area(&Colours::side);
    side->setObjectName(QStringLiteral("side"));
    auto* rows = new QVBoxLayout(side);
    setMeasures(rows, {10, 14, 0, 10}, 10);
    rows->addWidget(m_list, 1);
    columns->addWidget(side);
    auto* line = new Area(&Colours::line);
    line->setFixedWidth(1);
    columns->addWidget(line);

    auto* page = new Area(&Colours::win);
    auto* inner = new QHBoxLayout(page);
    setMeasures(inner, {4, 4, 4, 4}, 0); // for the focus ring
    m_text->setObjectName(QStringLiteral("text"));
    inner->addWidget(m_text);
    columns->addWidget(page, 1);

    for (QWidget* widget : std::initializer_list<QWidget*>{m_list, m_text})
        widget->installEventFilter(this);
    connect(m_list, &HelpList::chosenByUser, this, &HelpWindow::showPart);
    connect(m_text, &QTextBrowser::anchorClicked, this, [this](const QUrl& link) { showPart(link.fragment()); });
    new FocusRing(this);

    choose();
    updateWords();
    connect(&m_scheme, &AppearanceSource::changed, this, &HelpWindow::updateLook);
    updateLook();
    resize(leastWindowSize(m_look, 1'000, 640, roomFor(*this)));
    m_list->setFocus();
}

HelpWindow::~HelpWindow() { delete m_text; } // it uses the document until its end

void HelpWindow::choose()
{
    m_parts = shownHelp(builtInHelp(m_wording.language()), m_facts, false);
    m_list->show(m_parts);
    if (indexOf(m_parts, m_part) < 0)
        m_part = m_parts.isEmpty() ? QString() : m_parts.first().id;
    m_list->choose(m_part);
}

void HelpWindow::showPart(const QString& id)
{
    if (indexOf(m_parts, id) < 0)
        return;
    m_part = id;
    m_list->choose(id);
    draw();
    m_text->verticalScrollBar()->setValue(0);
}

void HelpWindow::draw()
{
    const qsizetype at = indexOf(m_parts, m_part);
    auto document = helpDocument(at < 0 ? HelpPart() : m_parts[at], m_look, m_wording);
    m_text->setDocument(document.get());
    m_document = std::move(document); // the one before was in use until now
    m_text->setAccessibleName(at < 0 ? QString() : m_parts[at].title);
}

void HelpWindow::updateWords()
{
    setWindowTitle(m_wording(text::helpTitle));
    m_list->setAccessibleName(m_wording(text::helpParts));
}

void HelpWindow::updateLook()
{
    m_look = m_scheme.look();
    setMinimumSize(leastWindowSize(m_look, 760, 480, roomFor(*this)));
    setFont(m_look.font(15));
    setPalette(paletteOf(m_look.colours()));
    setStyleSheet(styleSheetOf(m_look));
    findChild<QWidget*>(QStringLiteral("side"))->setFixedWidth(m_look.px(290));
    applyLook(this, m_look);
    m_text->setLook(m_look);
    draw();
}

void HelpWindow::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    setMinimumSize(leastWindowSize(m_look, 760, 480, roomFor(*this))); // now the title bar is known
}

void HelpWindow::closeEvent(QCloseEvent* event)
{
    event->accept();
    emit closed();
}

bool HelpWindow::handleKey(const QKeyEvent& event)
{
    if (event.key() == Qt::Key_Escape && event.modifiers() == Qt::NoModifier) {
        close();
        return true;
    }
    return false;
}

bool HelpWindow::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::KeyPress && handleKey(*static_cast<QKeyEvent*>(event)))
        return true;
    return QWidget::eventFilter(watched, event);
}

} // namespace clip::app

#include "help_window.moc"
