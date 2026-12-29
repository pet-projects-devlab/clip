#include "program_dialog.hpp"
#include "program_icons.hpp"

#include <QBoxLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QStyledItemDelegate>

#include <algorithm>

namespace clip::app {

namespace {

enum Role { IndexRole = Qt::UserRole, IdRole }; // of the choice, and its first id

// Draws icon and name, and below it the id where two programs have the same name.
class ChoiceDelegate : public QStyledItemDelegate {
public:
    ChoiceDelegate(ProgramIcons& icons, const Look& look, const QList<Choice>& choices, QObject* parent)
        : QStyledItemDelegate(parent), m_icons(icons), m_look(look), m_choices(choices)
    {
    }
    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex& index) const override
    {
        const int name = QFontMetrics(m_look.font(15)).height(), id = QFontMetrics(m_look.font(12)).height();
        return {0, name + (isIdShown(index) ? id : 0) + m_look.px(12)};
    }
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        const Colours& colours = m_look.colours();
        const bool isHeading = !index.data(IndexRole).isValid();
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->fillRect(option.rect, option.state & QStyle::State_Selected ? colours.accbg : colours.field);
        QRect area = option.rect.adjusted(m_look.px(12), 0, -m_look.px(12), 0);
        const auto write = [&](const QString& text, const QFont& font, const QColor& colour, const QRect& place) {
            painter->setFont(font);
            painter->setPen(colour);
            painter->drawText(place, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine,
                              QFontMetrics(font).elidedText(text, Qt::ElideRight, place.width()));
        };
        const QString text = index.data().toString();
        if (isHeading) {
            write(text, m_look.font(13, QFont::DemiBold), colours.mute, area);
        } else {
            const int size = m_look.px(20);
            const Exclusion& exclusion = m_choices[index.data(IndexRole).toLongLong()].exclusion;
            m_icons.draw(*painter, QRectF(area.left(), area.center().y() - size / 2.0, size, size), {exclusion.ids.first(), exclusion.name}, colours.mute);
            area.setLeft(area.left() + size + m_look.px(12));
            if (isIdShown(index)) {
                const int below = QFontMetrics(m_look.font(12)).height() + m_look.px(4);
                write(exclusion.ids.first(), m_look.font(12), colours.mute, area.adjusted(0, area.height() - below, 0, -m_look.px(4)));
                area.setBottom(area.bottom() - below + m_look.px(4));
            }
            write(text, m_look.font(15), colours.ink, area);
        }
        painter->restore();
    }

private:
    bool isIdShown(const QModelIndex& index) const
    {
        return index.data(IndexRole).isValid() && m_choices[index.data(IndexRole).toLongLong()].isNameShared;
    }

    ProgramIcons& m_icons;
    const Look m_look;
    const QList<Choice>& m_choices;
};

} // namespace

ProgramDialog::ProgramDialog(ProgramIcons& icons, HistoryService& service, const QList<Exclusion>& excluded, const Wording& wording,
                             const Look& look, QWidget* parent)
    : QDialog(parent), m_icons(icons), m_excluded(excluded), m_wording(wording), m_look(look)
{
    setObjectName(QStringLiteral("programDialog"));
    setAttribute(Qt::WA_DeleteOnClose);
    setFont(m_look.font(15));
    setWindowTitle(m_wording(text::addProgram));
    auto* rows = new QVBoxLayout(this);
    rows->setContentsMargins(m_look.px(20), m_look.px(20), m_look.px(20), m_look.px(20));
    rows->setSpacing(m_look.px(12));
    new FocusRing(this);

    auto* field = new FieldFrame;
    field->setMinimumHeight(m_look.px(38));
    auto* columns = new QHBoxLayout(field);
    columns->setContentsMargins(m_look.px(14), 2, m_look.px(14), 2);
    columns->setSpacing(m_look.px(10));
    m_search = new QLineEdit;
    m_search->setObjectName(QStringLiteral("programSearch"));
    m_search->setFrame(false);
    m_search->setMaxLength(200);
    m_search->setPlaceholderText(m_wording(text::findProgram));
    m_search->setAccessibleName(m_wording(text::findProgram));
    m_search->installEventFilter(this);
    field->setField(m_search);
    columns->addWidget(new Symbol(Icon::Search, &Colours::mute));
    columns->addWidget(m_search, 1);
    rows->addWidget(field);

    auto* frame = new FieldFrame; // shows the focus of the list
    auto* inside = new QVBoxLayout(frame);
    inside->setContentsMargins(3, m_look.px(6), 3, m_look.px(6));
    m_list = new QListWidget;
    m_list->setObjectName(QStringLiteral("programs"));
    m_list->setAccessibleName(m_wording(text::addProgram));
    m_list->setFrameShape(QFrame::NoFrame);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_list->setItemDelegate(new ChoiceDelegate(m_icons, m_look, m_choices, m_list));
    frame->setField(m_list);
    inside->addWidget(m_list, 1);
    m_nothing = new Label(QStringLiteral("nothingFound"), 14, &Colours::mute);
    m_nothing->setText(m_wording(text::programNotFound));
    m_nothing->setWordWrap(true);
    m_nothing->setContentsMargins(m_look.px(12), 0, m_look.px(12), 0);
    inside->addWidget(m_nothing);
    m_nothing->hide();
    rows->addWidget(frame, 1);

    auto* buttons = new QHBoxLayout;
    buttons->setSpacing(m_look.px(8));
    buttons->addStretch();
    auto* cancel = new Button(Button::Kind::Normal, QStringLiteral("cancel"));
    cancel->setLabel(m_wording(text::cancel));
    m_choose = new Button(Button::Kind::Main, QStringLiteral("choose"));
    m_choose->setLabel(m_wording(text::choose));
    for (Button* button : {cancel, m_choose}) {
        button->setAutoDefault(false); // Enter belongs to the search and the list
        buttons->addWidget(button);
    }
    rows->addLayout(buttons);
    connect(cancel, &Button::clicked, this, &QDialog::reject);
    connect(m_choose, &Button::clicked, this, &ProgramDialog::choose);
    connect(m_search, &QLineEdit::returnPressed, this, &ProgramDialog::choose);
    connect(m_search, &QLineEdit::textChanged, this, &ProgramDialog::showChoices);
    connect(m_list, &QListWidget::itemActivated, this, &ProgramDialog::choose);
    connect(m_list, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* current) { m_choose->setEnabled(current != nullptr); });
    connect(&m_icons, &ProgramIcons::entriesRead, this, &ProgramDialog::readChoices);
    connect(&m_icons, &ProgramIcons::changed, m_list->viewport(), qOverload<>(&QWidget::update));

    m_icons.prepare();
    service.programs(this, [this](const Result<QList<Program>>& programs) {
        m_ofHistory = programs ? programs.value() : QList<Program>(); // without it the installed ones are still there
        readChoices();
    });
    m_choose->setEnabled(false);
    applyLook(this, m_look);
    resize(m_look.px(480), m_look.px(520));
    m_search->setFocus();
}

void ProgramDialog::readChoices()
{
    if (!m_ofHistory)
        return;
    // Those of the history do not wait for the installed ones.
    m_choices = choices(*m_ofHistory, m_icons.entries() ? m_icons.entries()->all() : QList<recorder::DesktopEntry>(), m_excluded);
    showChoices();
}

void ProgramDialog::showChoices()
{
    const QListWidgetItem* const current = m_list->currentItem();
    const QString before = current ? current->data(IdRole).toString() : QString();
    const QString words = m_search->text().trimmed();
    m_list->clear();
    std::optional<bool> group;
    QListWidgetItem* first = nullptr;
    for (qsizetype i = 0; i < m_choices.size(); ++i) {
        const Choice& choice = m_choices[i];
        if (!choice.exclusion.name.contains(words, Qt::CaseInsensitive))
            continue;
        if (group != choice.isInHistory) {
            group = choice.isInHistory;
            auto* heading = new QListWidgetItem(m_wording(*group ? text::inTheHistory : text::installedPrograms), m_list);
            heading->setFlags(Qt::NoItemFlags);
        }
        auto* item = new QListWidgetItem(choice.exclusion.name, m_list);
        item->setData(IndexRole, i);
        item->setData(IdRole, choice.exclusion.ids.first());
        if (choice.isNameShared)
            item->setData(Qt::AccessibleDescriptionRole, choice.exclusion.ids.first());
        if (!first || choice.exclusion.ids.first() == before)
            first = item;
    }
    m_list->setCurrentItem(first);
    m_choose->setEnabled(first != nullptr);
    m_list->setVisible(first != nullptr);
    m_nothing->setVisible(!first && m_ofHistory && m_icons.entries());
}

void ProgramDialog::choose()
{
    const QListWidgetItem* const current = m_list->currentItem();
    if (!current || !isVisible())
        return;
    const Exclusion exclusion = m_choices[current->data(IndexRole).toLongLong()].exclusion;
    accept();
    emit chosen(exclusion);
}

bool ProgramDialog::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_search && event->type() == QEvent::KeyPress) {
        auto* key = static_cast<QKeyEvent*>(event);
        switch (key->key()) {
        case Qt::Key_Up:
        case Qt::Key_Down:
        case Qt::Key_PageUp:
        case Qt::Key_PageDown:
            QCoreApplication::sendEvent(m_list, event);
            return true;
        default:
            break;
        }
    }
    return QDialog::eventFilter(watched, event);
}

} // namespace clip::app
