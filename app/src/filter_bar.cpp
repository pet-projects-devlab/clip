#include "filter_bar.hpp"
#include "entry_list.hpp"
#include "program_icons.hpp"

#include <QBoxLayout>
#include <QCalendarWidget>
#include <QMenu>
#include <QTextCharFormat>

namespace clip::app {

namespace {

const Text& textOf(TimeChoice choice)
{
    switch (choice) {
    case TimeChoice::Any: return text::anyTime;
    case TimeChoice::Today: return text::today;
    case TimeChoice::Yesterday: return text::yesterday;
    case TimeChoice::Last7Days: return text::last7Days;
    case TimeChoice::Last30Days: return text::last30Days;
    case TimeChoice::Dates: break;
    }
    return text::chooseDates;
}

QCalendarWidget* calendar(const QString& name, QDate selected, QDate today, const Wording& wording, const Look& look)
{
    auto* calendar = new QCalendarWidget;
    calendar->setObjectName(name);
    calendar->setLocale(wording.locale());
    calendar->setFirstDayOfWeek(Qt::Monday);
    calendar->setVerticalHeaderFormat(QCalendarWidget::NoVerticalHeader);
    calendar->setMaximumDate(std::max(selected, today));
    calendar->setSelectedDate(selected);
    QTextCharFormat plain; // Qt's own red weekends are hard to read on dark
    plain.setForeground(look.colours().ink);
    plain.setBackground(look.colours().field);
    calendar->setHeaderTextFormat(plain);
    calendar->setWeekdayTextFormat(Qt::Saturday, plain);
    calendar->setWeekdayTextFormat(Qt::Sunday, plain);
    return calendar;
}

} // namespace

Query queryFor(const QString& words, const Filters& filters, QDate today)
{
    Query query;
    query.words = words;
    if (filters.type)
        query.types = {*filters.type};
    query.pinnedOnly = filters.pinned;
    if (filters.program)
        query.programId = filters.program->id;

    QDate first = today, last = today;
    switch (filters.time) {
    case TimeChoice::Any: return query;
    case TimeChoice::Today: break;
    case TimeChoice::Yesterday: first = last = today.addDays(-1); break;
    case TimeChoice::Last7Days: first = today.addDays(-6); break;
    case TimeChoice::Last30Days: first = today.addDays(-29); break;
    case TimeChoice::Dates: first = filters.firstDay; last = filters.lastDay; break;
    }
    query.fromMs = first.startOfDay().toMSecsSinceEpoch();
    query.toMs = last.addDays(1).startOfDay().toMSecsSinceEpoch();
    return query;
}

FilterBar::FilterBar(const Wording& wording, ProgramIcons& icons, QWidget* parent)
    : QWidget(parent), m_wording(wording), m_icons(icons), m_look(false, font()), m_left(new QWidget), m_right(new QWidget),
      m_layout(new QBoxLayout(QBoxLayout::LeftToRight, this))
{
    m_layout->setContentsMargins(0, 0, 0, 0);
    m_layout->addWidget(m_left, 0, Qt::AlignLeft);
    m_layout->addWidget(m_right, 0, Qt::AlignRight);
    auto* left = new QHBoxLayout(m_left);
    auto* right = new QHBoxLayout(m_right);
    left->setContentsMargins(0, 0, 0, 0);
    right->setContentsMargins(0, 0, 0, 0);

    const auto chip = [&](const char* name, const Text& label, std::optional<Icon> symbol, QHBoxLayout* place) {
        auto* button = new Button(Button::Kind::Chip, QString::fromLatin1(name));
        m_wording.keep(button, [this, button, &label] { button->setLabel(m_wording(label)); });
        if (symbol)
            button->setSymbol(*symbol);
        place->addWidget(button);
        return button;
    };
    const auto type = [&](const char* name, const Text& label, std::optional<Icon> symbol, std::optional<EntryType> value) {
        Button* button = chip(name, label, symbol, left);
        button->setCheckable(true);
        m_types << std::pair(button, value);
        connect(button, &Button::clicked, this, [this, value] {
            Filters filters = m_filters;
            filters.type = value;
            set(filters);
        });
    };
    type("chipAll", text::all, {}, {});
    type("chipText", text::texts, Icon::Text, EntryType::Text);
    type("chipLinks", text::links, Icon::Link, EntryType::Link);
    type("chipPictures", text::pictures, Icon::Image, EntryType::Image);
    type("chipFiles", text::filesFilter, Icon::File, EntryType::Files);
    m_pinned = chip("chipPinned", text::pinned, Icon::Pin, left);
    m_pinned->setCheckable(true);
    connect(m_pinned, &Button::clicked, this, [this](bool checked) {
        Filters filters = m_filters;
        filters.pinned = checked;
        set(filters);
    });
    m_time = chip("time", text::anyTime, Icon::Clock, right);
    m_time->setTrailingSymbol(Icon::Chevron);
    connect(m_time, &Button::clicked, this, &FilterBar::openTimeMenu);
    m_program = chip("program", text::program, {}, right);
    m_program->setTrailingSymbol(Icon::Chevron);
    connect(m_program, &Button::clicked, this, &FilterBar::programsWanted);
    m_wording.keep(this, [this] {
        showChoice();
        fillDates();
    });
}

void FilterBar::setLook(const Look& look)
{
    m_look = look;
    m_layout->setSpacing(look.px(8));
    m_left->layout()->setSpacing(look.px(8));
    m_right->layout()->setSpacing(look.px(8));
    for (QWidget* group : {m_left, m_right}) // they come after the bar otherwise, and it needs their new width
        applyLook(group, look);
    arrange();
    fillDates();
}

QSize FilterBar::minimumSizeHint() const
{
    return {std::max(m_left->sizeHint().width(), m_right->sizeHint().width()), QWidget::minimumSizeHint().height()};
}

void FilterBar::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    arrange();
}

void FilterBar::arrange()
{
    // Time and program go into a line of their own when both groups do not fit into one.
    const bool fits = m_left->sizeHint().width() + m_layout->spacing() + m_right->sizeHint().width() <= width();
    m_layout->setDirection(fits ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
}

void FilterBar::clear()
{
    m_filters = {};
    showChoice();
}

void FilterBar::set(const Filters& filters)
{
    const bool isNew = filters != m_filters;
    m_filters = filters;
    showChoice(); // also if nothing is new, because a click has switched the chip off
    if (isNew)
        emit changed();
}

void FilterBar::showChoice()
{
    for (const auto& [button, value] : m_types)
        button->setChecked(value == m_filters.type);
    m_pinned->setChecked(m_filters.pinned);
    m_time->setLabel(m_filters.time == TimeChoice::Dates
                         ? m_wording.day(m_filters.firstDay, m_today) + QStringLiteral(" – ") + m_wording.day(m_filters.lastDay, m_today)
                         : m_wording(textOf(m_filters.time)));
    m_program->setLabel(m_filters.program ? shortened(programName(*m_filters.program), 60) : m_wording(text::program));
    for (Button* button : {m_time, m_program}) {
        button->setCheckable(true);
        button->setChecked(button == m_time ? m_filters.time != TimeChoice::Any : m_filters.program.has_value());
    }
    arrange();
}

void FilterBar::openMenu(QMenu* menu, Button* under)
{
    showChoice(); // the click has switched the chip
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->popup(under->mapToGlobal(QPoint(0, under->height() + m_look.px(4))));
}

void FilterBar::openTimeMenu()
{
    auto* menu = new QMenu(this);
    for (const TimeChoice choice : {TimeChoice::Any, TimeChoice::Today, TimeChoice::Yesterday, TimeChoice::Last7Days,
                                    TimeChoice::Last30Days, TimeChoice::Dates}) {
        menu->addAction(m_wording(textOf(choice)), this, [this, choice] {
            if (choice == TimeChoice::Dates) {
                openDates();
                return;
            }
            Filters filters = m_filters;
            filters.time = choice;
            set(filters);
        });
    }
    openMenu(menu, m_time);
}

DatesDialog::DatesDialog(QWidget* parent, QDate today, QDate firstDay, QDate lastDay)
    : QDialog(parent), m_today(today), m_firstDay(firstDay), m_lastDay(lastDay)
{
    setAttribute(Qt::WA_DeleteOnClose);
}

QDate DatesDialog::firstDay() const { return m_first ? m_first->selectedDate() : m_firstDay; }
QDate DatesDialog::lastDay() const { return m_last ? m_last->selectedDate() : m_lastDay; }

void DatesDialog::fill(const Wording& wording, const Look& look)
{
    const QDate firstDay = this->firstDay(), lastDay = this->lastDay();
    QWidget* focused = focusWidget();
    while (focused && focused->parentWidget() != this) // a calendar has many parts
        focused = focused->parentWidget();
    const QString focusedName = focused ? focused->objectName() : QString();
    const auto page = [](const QCalendarWidget* calendar) { return calendar ? QDate(calendar->yearShown(), calendar->monthShown(), 1) : QDate(); };
    const QDate firstPage = page(m_first), lastPage = page(m_last);
    qDeleteAll(findChildren<QWidget*>(Qt::FindDirectChildrenOnly));
    delete layout();

    setWindowTitle(wording(text::datesTitle));
    setFont(look.font(15));
    m_first = calendar(QStringLiteral("firstDay"), firstDay, m_today, wording, look);
    m_last = calendar(QStringLiteral("lastDay"), lastDay, m_today, wording, look);
    for (const auto& [shown, day] : {std::pair(m_first, firstPage), std::pair(m_last, lastPage)}) {
        if (day.isValid())
            shown->setCurrentPage(day.year(), day.month());
    }

    auto* rows = new QVBoxLayout(this);
    setMeasures(rows, {16, 16, 16, 16}, 16);
    auto* calendars = new QHBoxLayout;
    setMeasures(calendars, {}, 16);
    for (const auto& [text, widget] : {std::pair(&text::firstDay, m_first), std::pair(&text::lastDay, m_last)}) {
        auto* column = new QVBoxLayout;
        auto* label = new Label({}, 13, &Colours::mute, QFont::DemiBold);
        label->setText(wording(*text));
        column->addWidget(label);
        column->addWidget(widget);
        calendars->addLayout(column);
    }
    rows->addLayout(calendars);
    auto* buttons = new QHBoxLayout;
    buttons->addStretch();
    auto* cancel = new Button(Button::Kind::Normal, QStringLiteral("cancel"));
    cancel->setLabel(wording(text::cancel));
    auto* choose = new Button(Button::Kind::Main, QStringLiteral("choose"));
    choose->setLabel(wording(text::choose));
    buttons->addWidget(cancel);
    buttons->addWidget(choose);
    rows->addLayout(buttons);

    connect(cancel, &Button::clicked, this, &QDialog::reject);
    connect(choose, &Button::clicked, this, &QDialog::accept);
    applyLook(this, look);
    if (isVisible()) {
        for (QWidget* widget : findChildren<QWidget*>(Qt::FindDirectChildrenOnly))
            widget->show();
        adjustSize();
    }
    if (auto* again = focusedName.isEmpty() ? nullptr : findChild<QWidget*>(focusedName))
        again->setFocus(); // only now, because hidden widgets do not get it
}

DatesDialog* askForDates(QWidget* parent, const Wording& wording, const Look& look, QDate today, QDate firstDay, QDate lastDay,
                         std::function<void(QDate, QDate)> chosen)
{
    auto* dialog = new DatesDialog(parent, today, firstDay, lastDay);
    dialog->fill(wording, look);
    QObject::connect(dialog, &QDialog::accepted, dialog, [=] {
        const QDate one = dialog->firstDay(), other = dialog->lastDay();
        chosen(std::min(one, other), std::max(one, other));
    });
    dialog->open();
    return dialog;
}

void FilterBar::fillDates()
{
    if (m_dates)
        m_dates->fill(m_wording, m_look);
}

void FilterBar::openDates()
{
    const bool hasDates = m_filters.time == TimeChoice::Dates;
    m_dates = askForDates(this, m_wording, m_look, m_today, hasDates ? m_filters.firstDay : m_today, hasDates ? m_filters.lastDay : m_today,
                [this](QDate first, QDate last) {
                    Filters filters = m_filters;
                    filters.time = TimeChoice::Dates;
                    filters.firstDay = first;
                    filters.lastDay = last;
                    set(filters);
                });
}

void FilterBar::showPrograms(const QList<Program>& programs)
{
    auto* menu = new QMenu(this);
    const auto add = [&](const QString& name, const std::optional<Program>& program) {
        return menu->addAction(QString(name).replace(u'&', QStringLiteral("&&")), this, [this, program] {
            Filters filters = m_filters;
            filters.program = program;
            set(filters);
        });
    };
    add(m_wording(text::allPrograms), std::nullopt);
    for (const Program& program : programs) {
        QAction* const action = add(shortened(programName(program), 60), program);
        const auto showIcon = [this, action, program] {
            action->setIcon(m_icons.iconOf(program, m_look.px(16), devicePixelRatioF(), m_look.colours().mute));
        };
        showIcon();
        connect(&m_icons, &ProgramIcons::changed, action, showIcon);
    }
    openMenu(menu, m_program);
}

} // namespace clip::app
