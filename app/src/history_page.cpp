#include "history_page.hpp"
#include "filter_bar.hpp"
#include "flow_layout.hpp"

#include <QBoxLayout>
#include <QDialog>
#include <QDir>
#include <QMenu>

#include <memory>

namespace clip::app {

namespace {

constexpr qint64 dayMs = 86'400'000;

const Text& textOf(ClearChoice choice)
{
    switch (choice) {
    case ClearChoice::LastHour: return text::clearLastHour;
    case ClearChoice::Today: return text::clearToday;
    case ClearChoice::OlderThan30Days: return text::clearOlderThan30Days;
    case ClearChoice::OlderThanYear: return text::clearOlderThanYear;
    case ClearChoice::Dates: break;
    }
    return text::chooseDates;
}

} // namespace

HistoryStore::Range rangeFor(ClearChoice choice, const QDateTime& now, QDate firstDay, QDate lastDay)
{
    const qint64 ms = now.toMSecsSinceEpoch();
    HistoryStore::Range range;
    switch (choice) {
    case ClearChoice::LastHour:
        range.fromMs = ms - 3'600'000;
        range.toMs = ms + 1; // this moment is part of it
        break;
    case ClearChoice::Today:
        range.fromMs = now.date().startOfDay().toMSecsSinceEpoch();
        range.toMs = ms + 1;
        break;
    case ClearChoice::OlderThan30Days: range.toMs = ms - 30 * dayMs; break;
    case ClearChoice::OlderThanYear: range.toMs = ms - 365 * dayMs; break;
    case ClearChoice::Dates:
        range.fromMs = firstDay.startOfDay().toMSecsSinceEpoch();
        range.toMs = lastDay.addDays(1).startOfDay().toMSecsSinceEpoch();
        break;
    }
    return range;
}

HistoryPage::HistoryPage(Retention& retention, const Wording& wording, const Clock& clock, const Look& look)
    : m_retention(retention), m_wording(wording), m_clock(clock), m_look(look), m_rows(new QVBoxLayout(this))
{
    m_rows->setContentsMargins(m_look.px(30), m_look.px(26), m_look.px(30), m_look.px(26));
    m_rows->setSpacing(m_look.px(8));
    const auto heading = [&](const Text& words, double size, QFont::Weight weight, QColor Colours::* colour) {
        auto* label = new Label({}, size, colour, weight);
        label->setText(m_wording(words));
        label->setWordWrap(true);
        m_rows->addWidget(label);
    };
    heading(text::historyPage, 22, QFont::DemiBold, &Colours::ink);
    heading(text::historyPageHint, 15, QFont::Normal, &Colours::mute);
    m_notSaved = addLine("notSaved", &Colours::later);
    m_notSaved->setText(m_wording(text::settingsNotSaved));

    m_rows->addSpacing(m_look.px(12));
    heading(text::ageAndSize, 15, QFont::DemiBold, &Colours::ink);
    addRow(&text::keepEntries, &text::keepEntriesHint, nullptr, nullptr, choiceButton("keepEntries", text::keepEntries, Limit::Days));
    addRow(&text::keepPictures, &text::keepPicturesHint, nullptr, nullptr, choiceButton("keepPictures", text::keepPictures, Limit::PictureDays));
    addRow(&text::maxEntries, &text::maxEntriesHint, nullptr, nullptr, choiceButton("maxEntries", text::maxEntries, Limit::Entries));
    addRow(&text::maxSize, &text::maxSizeHint, nullptr, nullptr, choiceButton("maxSize", text::maxSize, Limit::Bytes));
    m_maxCopy = new Button(Button::Kind::Normal, QStringLiteral("maxCopy"));
    m_maxCopy->setTrailingSymbol(Icon::Chevron);
    m_maxCopy->setWidth(220);
    m_maxCopy->setAccessibleDescription(m_wording(text::maxCopy));
    connect(m_maxCopy, &Button::clicked, this, &HistoryPage::openCopySizes);
    addRow(&text::maxCopy, &text::maxCopyHint, nullptr, nullptr, m_maxCopy);
    m_pinnedExceed = addLine("pinnedExceed", &Colours::later);
    m_pinnedExceed->setText(m_wording(text::pinnedExceed));

    m_rows->addSpacing(m_look.px(16));
    heading(text::database, 15, QFont::DemiBold, &Colours::ink);
    m_size = new Label(QStringLiteral("size"), 15, &Colours::ink);
    m_path = new Label(QStringLiteral("path"), 13, &Colours::mute);
    m_path->setTextInteractionFlags(Qt::TextSelectableByMouse);
    const QString home = QDir::homePath() + u'/', path = m_retention.service().path();
    m_path->setText(path.startsWith(home) ? QStringLiteral("~/") + path.sliced(home.size()) : path);
    m_clear = new Button(Button::Kind::Normal, QStringLiteral("clearPart"));
    m_clear->setLabel(m_wording(text::clearPartMore));
    connect(m_clear, &Button::clicked, this, &HistoryPage::openClearing);
    addRow(nullptr, nullptr, m_size, m_path, m_clear);
    m_waiting = addLine("waiting", &Colours::mute);
    m_trouble = addLine("erasingTrouble", &Colours::later);
    m_clearingFailed = addLine("clearingFailed", &Colours::later);
    m_deleteAll = new Button(Button::Kind::Warning, QStringLiteral("deleteAll"));
    m_deleteAll->setLabel(m_wording(text::deleteAllMore));
    connect(m_deleteAll, &Button::clicked, this, &HistoryPage::openDeletion);
    addRow(&text::deleteHistory, &text::deleteHistoryHint, nullptr, nullptr, m_deleteAll);
    m_overwriting = addLine("overwriting", &Colours::mute);
    m_overwriting->setText(m_wording(text::overwriting));
    m_overwritingFailed = addLine("overwritingFailed", &Colours::later);
    m_deletingFailed = addLine("deletingFailed", &Colours::later);
    m_rows->addStretch();

    connect(&m_retention, &Retention::changed, this, &HistoryPage::show);
    connect(&m_retention.settings(), &Settings::changed, this, &HistoryPage::show);
    connect(&m_retention.settings(), &Settings::saveFailed, this, &HistoryPage::show);
    show();
    m_retention.service().askOverview();
}

void HistoryPage::addRow(const Text* title, const Text* hint, Label* titleLabel, Label* hintLabel, Button* button)
{
    if (!titleLabel) {
        titleLabel = new Label({}, 15, &Colours::ink);
        titleLabel->setText(m_wording(*title));
        hintLabel = new Label({}, 13, &Colours::mute);
        hintLabel->setText(m_wording(*hint));
    }
    auto* columns = new QHBoxLayout;
    columns->setSpacing(m_look.px(16));
    auto* words = new QVBoxLayout;
    words->setSpacing(m_look.px(2));
    for (Label* label : {titleLabel, hintLabel}) {
        label->setWordWrap(true);
        words->addWidget(label);
    }
    columns->addLayout(words, 1);
    columns->addWidget(button, 0, Qt::AlignVCenter);
    m_rows->addLayout(columns);
    auto* line = new Area(&Colours::line);
    line->setFixedHeight(1);
    m_rows->addWidget(line);
}

Label* HistoryPage::addLine(const char* name, QColor Colours::* colour)
{
    auto* label = new Label(QString::fromLatin1(name), 14, colour);
    label->setWordWrap(true);
    label->hide();
    m_rows->addWidget(label);
    return label;
}

Button* HistoryPage::choiceButton(const char* name, const Text& title, Limit limit)
{
    auto* button = new Button(Button::Kind::Normal, QString::fromLatin1(name));
    button->setTrailingSymbol(Icon::Chevron);
    button->setWidth(220); // so that all of them are equally wide
    button->setAccessibleDescription(m_wording(title));
    connect(button, &Button::clicked, this, [=, this] { openChoices(button, limit); });
    m_choices << std::pair(button, limit);
    return button;
}

namespace {

std::optional<qint64> valueOf(const KeepRules& rules, int limit)
{
    switch (limit) {
    case 0: return rules.days ? std::optional<qint64>(*rules.days) : std::nullopt;
    case 1: return rules.pictureDays ? std::optional<qint64>(*rules.pictureDays) : std::nullopt;
    case 2: return rules.entries;
    default: return rules.bytes;
    }
}

void setValue(KeepRules& rules, int limit, std::optional<qint64> value)
{
    const auto days = value ? std::optional(static_cast<int>(*value)) : std::nullopt;
    switch (limit) {
    case 0: rules.days = days; break;
    case 1: rules.pictureDays = days; break;
    case 2: rules.entries = value; break;
    default: rules.bytes = value;
    }
}

// Of one copy. The limit counts in 1024 x 1024 bytes, and nobody needs to know.
QString megabytes(const Wording& wording, qint64 bytes)
{
    return wording.size(bytes / (1024 * 1024) * 1'000'000);
}

} // namespace

QString HistoryPage::shown(Limit limit, std::optional<qint64> value) const
{
    if (!value)
        return m_wording(limit == Limit::PictureDays ? text::likeOtherEntries : text::noLimit);
    switch (limit) {
    case Limit::Days:
    case Limit::PictureDays: return *value == 365 ? m_wording(text::oneYear) : m_wording.count(text::days, *value);
    case Limit::Entries: return m_wording.number(*value);
    case Limit::Bytes: break;
    }
    return m_wording.size(*value);
}

void HistoryPage::openChoices(Button* button, Limit limit)
{
    QList<qint64> values;
    switch (limit) {
    case Limit::Days:
    case Limit::PictureDays: values = {365, 180, 90, 30, 7, 1}; break;
    case Limit::Entries: values = {100'000, 10'000, 1'000}; break;
    case Limit::Bytes: values = {5'000'000'000, 2'000'000'000, 1'000'000'000, 500'000'000}; break;
    }
    const std::optional<qint64> now = valueOf(m_retention.settings().keepRules(), static_cast<int>(limit));
    if (now && !values.contains(*now)) { // from the file
        values << *now;
        std::ranges::sort(values, std::greater());
    }
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    const auto add = [&](std::optional<qint64> value) {
        QAction* const action = menu->addAction(shown(limit, value), this, [=, this] { choose(limit, value); });
        action->setCheckable(true);
        action->setChecked(value == now);
        if (value == now)
            menu->setActiveAction(action);
    };
    add({});
    for (const qint64 value : values)
        add(value);
    menu->popup(button->mapToGlobal(QPoint(0, button->height() + m_look.px(4))));
}

void HistoryPage::openCopySizes()
{
    constexpr qint64 megabyte = 1024 * 1024;
    QList<qint64> sizes{64 * megabyte, 20 * megabyte, 5 * megabyte};
    const qint64 now = m_retention.settings().maxCopyBytes();
    if (!sizes.contains(now)) { // from the file
        sizes << now;
        std::ranges::sort(sizes, std::greater());
    }
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    for (const qint64 size : std::as_const(sizes)) {
        QAction* const action = menu->addAction(megabytes(m_wording, size), this, [this, size] { m_retention.settings().setMaxCopyBytes(size); });
        action->setCheckable(true);
        action->setChecked(size == now);
        if (size == now)
            menu->setActiveAction(action);
    }
    menu->popup(m_maxCopy->mapToGlobal(QPoint(0, m_maxCopy->height() + m_look.px(4))));
}

void HistoryPage::choose(Limit limit, std::optional<qint64> value)
{
    KeepRules rules = m_retention.settings().keepRules();
    setValue(rules, static_cast<int>(limit), value);
    if (rules == m_retention.settings().keepRules())
        return;
    // Another limit may have been chosen while this one was counted.
    const auto agreed = [this, limit, value] {
        KeepRules present = m_retention.settings().keepRules();
        setValue(present, static_cast<int>(limit), value);
        m_retention.setKeepRules(present);
    };
    m_retention.reportCounting({});
    if (m_retention.trouble()) { // nobody can say what it applies to
        agreed();
        return;
    }
    m_retention.service().outdated(rules, m_retention.nowMs(), this, [this, agreed, limit](const Result<qint64>& count) {
        if (!count) {
            m_retention.reportCounting(count.error());
            return;
        }
        if (count.value() == 0) {
            agreed();
            return;
        }
        QBoxLayout* rows = nullptr;
        QDialog* dialog = dialogWith("limitQuestion", rows, text::remove);
        auto* question = new Label(QStringLiteral("question"), 15, &Colours::ink);
        question->setWordWrap(true);
        question->setText(m_wording(limit == Limit::Bytes ? text::aboutToDeleteAround : text::aboutToDelete, m_wording.number(count.value())));
        rows->addWidget(question);
        addButtons(dialog, rows, text::remove);
        connect(dialog, &QDialog::accepted, this, agreed);
        applyLook(dialog, m_look);
        dialog->open();
    });
}

QDialog* HistoryPage::dialogWith(const char* name, QBoxLayout*& rows, const Text& title)
{
    auto* dialog = new QDialog(this);
    dialog->setObjectName(QString::fromLatin1(name));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setFont(m_look.font(15));
    dialog->setWindowTitle(m_wording(title));
    dialog->setMinimumWidth(m_look.px(460));
    rows = new QVBoxLayout(dialog);
    rows->setContentsMargins(m_look.px(20), m_look.px(20), m_look.px(20), m_look.px(20));
    rows->setSpacing(m_look.px(16));
    new FocusRing(dialog);
    return dialog;
}

Button* HistoryPage::addButtons(QDialog* dialog, QBoxLayout* rows, const Text& action)
{
    auto* buttons = new QHBoxLayout;
    buttons->setSpacing(m_look.px(8));
    buttons->addStretch();
    auto* cancel = new Button(Button::Kind::Normal, QStringLiteral("cancel"));
    cancel->setLabel(m_wording(text::cancel));
    auto* remove = new Button(Button::Kind::Warning, QStringLiteral("delete"));
    remove->setLabel(m_wording(action));
    buttons->addWidget(cancel);
    buttons->addWidget(remove);
    rows->addLayout(buttons);
    connect(cancel, &Button::clicked, dialog, &QDialog::reject);
    connect(remove, &Button::clicked, dialog, &QDialog::accept);
    cancel->setFocus();
    return remove;
}

void HistoryPage::openClearing()
{
    struct Choice {
        ClearChoice part = ClearChoice::LastHour;
        QDate firstDay, lastDay;
        bool picturesOnly = false;
        QDateTime askedAt;
        qint64 total = -1;  // of the history when it was counted
        qint64 copies = 0;  // saved until then
        quint64 number = 0; // of the counting
        // The beginning is that of the question; the last hour and today end now.
        HistoryStore::Range range(const QDateTime& now) const
        {
            HistoryStore::Range range = rangeFor(part, askedAt, firstDay, lastDay);
            if (part == ClearChoice::LastHour || part == ClearChoice::Today)
                range.toMs = now.toMSecsSinceEpoch() + 1;
            range.picturesOnly = picturesOnly;
            return range;
        }
    };
    const auto choice = std::make_shared<Choice>();
    choice->askedAt = m_clock();
    choice->firstDay = choice->lastDay = choice->askedAt.date();

    QBoxLayout* rows = nullptr;
    QDialog* dialog = dialogWith("clearing", rows, text::clearPart);
    auto* parts = new QWidget;
    auto* flow = new FlowLayout(m_look.px(8));
    parts->setLayout(flow);
    rows->addWidget(parts);
    auto* pictures = new Button(Button::Kind::Chip, QStringLiteral("onlyPictures"));
    pictures->setSymbol(Icon::Image);
    pictures->setLabel(m_wording(text::onlyPictures));
    pictures->setCheckable(true);
    rows->addWidget(pictures, 0, Qt::AlignLeft);
    auto* question = new Label(QStringLiteral("question"), 15, &Colours::ink);
    question->setWordWrap(true);
    rows->addWidget(question);
    auto* pinned = new Label({}, 13, &Colours::mute);
    pinned->setText(m_wording(text::pinnedStay));
    pinned->setWordWrap(true);
    rows->addWidget(pinned);

    QList<std::pair<Button*, ClearChoice>> buttons;
    for (const auto& [part, name] : {std::pair(ClearChoice::LastHour, "lastHour"), std::pair(ClearChoice::Today, "today"),
                                     std::pair(ClearChoice::OlderThan30Days, "olderThan30Days"),
                                     std::pair(ClearChoice::OlderThanYear, "olderThanYear"), std::pair(ClearChoice::Dates, "dates")}) {
        auto* button = new Button(Button::Kind::Chip, QString::fromLatin1(name));
        button->setCheckable(true);
        flow->addWidget(button);
        buttons << std::pair(button, part);
    }
    Button* remove = addButtons(dialog, rows, text::remove);
    remove->setEnabled(false); // until there is something to delete

    const auto count = [=, this] {
        for (const auto& [button, part] : buttons) {
            button->setChecked(part == choice->part);
            const QDate today = choice->askedAt.date();
            button->setLabel(part == ClearChoice::Dates && part == choice->part
                                 ? m_wording.day(choice->firstDay, today) + QStringLiteral(" – ") + m_wording.day(choice->lastDay, today)
                                 : m_wording(textOf(part)));
        }
        remove->setWaiting(true); // until the number is known
        choice->total = m_retention.overview() ? m_retention.overview()->total : -1;
        choice->copies = m_retention.savedCopies();
        m_retention.service().inRange(choice->range(m_clock()), dialog, [=, this, number = ++choice->number](const Result<qint64>& result) {
            if (number != choice->number)
                return;
            remove->setWaiting(false);
            remove->setEnabled(result && result.value() > 0);
            question->setText(!result               ? m_wording(text::readFailed, m_wording(reasonOf(result.error())))
                              : result.value() == 0 ? m_wording(text::nothingToDelete)
                                                    : m_wording(text::aboutToDelete, m_wording.number(result.value())));
            // The sentence came after the dialog had taken its size.
            dialog->layout()->activate();
            dialog->resize(dialog->width(), std::max(dialog->height(), dialog->layout()->totalHeightForWidth(dialog->width())));
        });
    };
    for (const auto& [button, part] : buttons) {
        connect(button, &Button::clicked, dialog, [=, this] {
            if (part != ClearChoice::Dates) {
                choice->part = part;
                count();
                return;
            }
            button->setChecked(choice->part == part); // until the dates are chosen
            askForDates(dialog, m_wording, m_look, choice->askedAt.date(), choice->firstDay, choice->lastDay, [=](QDate first, QDate last) {
                choice->part = ClearChoice::Dates;
                choice->firstDay = first;
                choice->lastDay = last;
                count();
            });
        });
    }
    connect(pictures, &Button::clicked, dialog, [=](bool isChecked) {
        choice->picturesOnly = isChecked;
        count();
    });
    // Copies that come meanwhile belong to the last hour and to today, also when an old entry is copied again.
    connect(&m_retention, &Retention::changed, dialog, [=, this] {
        if (m_retention.overview() && (m_retention.overview()->total != choice->total || m_retention.savedCopies() != choice->copies))
            count();
    });
    connect(dialog, &QDialog::accepted, this, [=, this] { m_retention.clear(choice->range(m_clock())); });
    count();
    applyLook(dialog, m_look);
    dialog->open();
}

void HistoryPage::openDeletion()
{
    QBoxLayout* rows = nullptr;
    QDialog* dialog = dialogWith("deletion", rows, text::deleteHistory);
    auto* question = new Label(QStringLiteral("question"), 15, &Colours::ink);
    question->setWordWrap(true);
    question->setText(m_wording(text::deleteEverything));
    rows->addWidget(question);
    if (const qsizetype kept = m_retention.keptFiles().size(); kept > 0) {
        auto* files = new Label(QStringLiteral("keptFiles"), 14, &Colours::mute);
        files->setWordWrap(true);
        files->setText(m_wording(text::keptFilesToo, m_wording.number(kept)));
        rows->addWidget(files);
    }
    addButtons(dialog, rows, text::deleteAll);
    connect(dialog, &QDialog::accepted, this, [this] { m_retention.deleteAll(); });
    applyLook(dialog, m_look);
    dialog->open();
}

void HistoryPage::show()
{
    const KeepRules& rules = m_retention.settings().keepRules();
    for (const auto& [button, limit] : std::as_const(m_choices))
        button->setLabel(shown(limit, valueOf(rules, static_cast<int>(limit))));
    m_maxCopy->setLabel(megabytes(m_wording, m_retention.settings().maxCopyBytes()));
    m_notSaved->setVisible(m_retention.settings().isSaveFailing());

    const std::optional<Overview>& overview = m_retention.overview();
    const std::optional<StoreError> trouble = m_retention.trouble();
    if (trouble)
        m_size->setText(m_wording.notOpened(*trouble, m_retention.service().path()));
    else if (overview)
        m_size->setText(m_wording(text::usedBy, m_wording.size(overview->bytes), m_wording.count(text::entries, overview->total)));
    else
        m_size->setText(m_wording(text::loading));
    m_pinnedExceed->setVisible(rules.bytes && overview && overview->pinnedBytes > *rules.bytes);

    const qint64 waiting = overview ? overview->waiting.entries : 0;
    m_waiting->setText(m_wording(text::waitingEntries, m_wording.number(waiting)));
    m_waiting->setVisible(waiting > 0);
    const auto say = [this](Label* label, const Text& sentence, const std::optional<StoreError>& reason) {
        if (reason)
            label->setText(m_wording(sentence, m_wording(reasonOf(*reason))));
        label->setVisible(reason.has_value());
    };
    say(m_trouble, text::erasingFails, waiting > 0 ? m_retention.erasingTrouble() : std::nullopt);
    if (m_retention.countingTrouble())
        say(m_clearingFailed, text::readFailed, m_retention.countingTrouble());
    else
        say(m_clearingFailed, text::clearingFailed, m_retention.clearingTrouble());
    say(m_deletingFailed, text::deletingFailed, m_retention.deletingTrouble());
    m_overwriting->setVisible(m_retention.isOverwriting() && !m_retention.overwritingTrouble());
    say(m_overwritingFailed, text::overwritingFails, m_retention.overwritingTrouble());

    const bool isBusy = m_retention.isDeletingAll();
    m_clear->setEnabled(!trouble && overview && !isBusy);
    m_deleteAll->setEnabled(!isBusy && (trouble ? trouble == StoreError::Damaged : overview.has_value()));
}

} // namespace clip::app
