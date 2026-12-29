#include "privacy_page.hpp"
#include "flow_layout.hpp"
#include "program_dialog.hpp"
#include "program_icons.hpp"
#include "recording_text.hpp"

#include <QApplication>
#include <QBoxLayout>
#include <QDialog>
#include <QPainter>

#include <algorithm>
#include <chrono>
#include <utility>

namespace clip::app {

namespace {

// A warning that belongs to the page.
class WarningBox : public QWidget, public Themed {
public:
    explicit WarningBox(const Look& look) : m_look(look)
    {
        auto* columns = new QHBoxLayout(this);
        columns->setContentsMargins(look.px(14), look.px(12), look.px(14), look.px(12));
        columns->setSpacing(look.px(12));
        columns->addWidget(new Symbol(Icon::Warning, &Colours::later), 0, Qt::AlignTop);
        m_contents = new QVBoxLayout;
        m_contents->setSpacing(look.px(8));
        columns->addLayout(m_contents, 1);
    }
    Label* add(const QString& name, const QString& words)
    {
        auto* label = new Label(name, 14, &Colours::ink);
        label->setText(words);
        label->setWordWrap(true);
        m_contents->addWidget(label);
        return label;
    }
    void add(Button* button) { m_contents->addWidget(button, 0, Qt::AlignLeft); }
    void setLook(const Look& look) override
    {
        m_look = look;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(m_look.colours().laterbg);
        painter.drawRoundedRect(rect(), m_look.px(8), m_look.px(8));
    }

private:
    Look m_look;
    QBoxLayout* m_contents;
};

struct Limit {
    const Text& words;
    bool isOnlyOnKde;
};
const Limit limits[] = {
    {text::limitAfterLeaving, false}, {text::limitAfterClosing, false},  {text::limitBeforeStart, false}, {text::limitNoAnswer, false},
    {text::limitX11Password, true},   {text::limitAfterLogin, true},     {text::limitCleanUp, false},
};

bool isOnKde() { return qgetenv("XDG_CURRENT_DESKTOP").split(':').contains("KDE"); }

// For a sentence with other words around it, which must stay in their order.
QString inSentence(const QString& name)
{
    const bool isTurning = std::ranges::any_of(name, [](QChar c) { return c.direction() == QChar::DirR || c.direction() == QChar::DirAL; });
    return isTurning ? QChar(0x2068) + name + QChar(0x2069) : name;
}

QString nameOf(const char* what, const Exclusion& exclusion) { return QLatin1StringView(what) + exclusion.ids.first(); }

} // namespace

PrivacyPage::PrivacyPage(PrivacyPageState& state, Retention& retention, Recording* recording, ProgramIcons& icons, const Wording& wording,
                         const Look& look)
    : m_state(state), m_retention(retention), m_recording(recording), m_icons(icons), m_wording(wording), m_look(look), m_rows(new QVBoxLayout(this))
{
    m_rows->setContentsMargins(m_look.px(30), m_look.px(26), m_look.px(30), m_look.px(26));
    m_rows->setSpacing(m_look.px(8));
    addHeading(text::privacyPage, 22, QFont::DemiBold, &Colours::ink);
    addHeading(text::privacyPageHint, 15, QFont::Normal, &Colours::mute);
    m_notSaved = new Label(QStringLiteral("notSaved"), 14, &Colours::later);
    m_notSaved->setText(m_wording(text::settingsNotSaved));
    m_notSaved->setWordWrap(true);
    m_rows->addWidget(m_notSaved);

    m_rows->addSpacing(m_look.px(12));
    addHeading(text::passwords, 15, QFont::DemiBold, &Colours::ink);
    addHeading(text::passwordsHint, 13, QFont::Normal, &Colours::mute);

    m_rows->addSpacing(m_look.px(16));
    addHeading(text::excludedPrograms, 15, QFont::DemiBold, &Colours::ink);
    addHeading(text::excludedProgramsHint, 13, QFont::Normal, &Colours::mute);
    if (m_recording) {
        auto* box = new WarningBox(m_look);
        m_nameless = box->add(QStringLiteral("nameless"), {});
        m_namelessBox = box;
        m_rows->addWidget(box);
        connect(m_recording, &Recording::changed, this, &PrivacyPage::showNaming);
        showNaming();
    }
    m_programs = new QVBoxLayout;
    m_rows->addLayout(m_programs);
    m_entriesFailed = new Label(QStringLiteral("entriesFailed"), 14, &Colours::later);
    m_entriesFailed->setWordWrap(true);
    m_entriesFailed->hide();
    m_rows->addWidget(m_entriesFailed);
    m_add = new Button(Button::Kind::Normal, QStringLiteral("addProgram"));
    m_add->setSymbol(Icon::Plus);
    m_add->setLabel(m_wording(text::addProgram));
    connect(m_add, &Button::clicked, this, &PrivacyPage::chooseProgram);
    m_rows->addWidget(m_add, 0, Qt::AlignLeft);
    addLimits();
    if (m_recording)
        addPause();
    m_rows->addStretch();

    m_nextCounts.setSingleShot(true);
    m_nextCounts.setInterval(1'000);
    connect(&m_nextCounts, &QTimer::timeout, this, [this] {
        if (std::exchange(m_areCountsWanted, false))
            askCounts();
    });
    connect(&m_retention, &Retention::changed, this, &PrivacyPage::wantCounts);
    connect(&m_retention, &Retention::changed, this, &PrivacyPage::showTrouble);
    const auto showSettings = [this] {
        m_notSaved->setVisible(m_retention.settings().isSaveFailing());
        showRows();
    };
    connect(&m_retention.settings(), &Settings::changed, this, showSettings);
    connect(&m_retention.settings(), &Settings::saveFailed, this, showSettings);
    connect(&m_icons, &ProgramIcons::entriesRead, this, &PrivacyPage::showRows);
    m_icons.prepare();
    showSettings();
    m_retention.service().askOverview();
    askCounts();
}

void PrivacyPage::addHeading(const Text& words, double size, QFont::Weight weight, QColor Colours::* colour)
{
    auto* label = new Label({}, size, colour, weight);
    label->setText(m_wording(words));
    label->setWordWrap(true);
    m_rows->addWidget(label);
}

void PrivacyPage::addLimits()
{
    auto* box = new WarningBox(m_look);
    box->add(QStringLiteral("limits"), m_wording(text::exclusionLimits));
    auto* more = new Button(Button::Kind::Normal, QStringLiteral("moreLimits"));
    more->setLabel(m_wording(text::more));
    box->add(more);
    QList<Label*> lines;
    for (const Limit& limit : limits) {
        if (!limit.isOnlyOnKde || isOnKde())
            lines << box->add(QStringLiteral("limit"), m_wording(limit.words));
    }
    const auto show = [=, this] {
        for (Label* line : lines)
            line->setVisible(m_state.isLimitsOpen);
        more->setTrailingSymbol(Icon::Chevron);
        more->setAccessibleDescription(m_wording(m_state.isLimitsOpen ? text::unfolded : text::folded));
    };
    connect(more, &Button::clicked, this, [=, this] {
        m_state.isLimitsOpen = !m_state.isLimitsOpen;
        show();
    });
    show();
    m_rows->addWidget(box);
}

void PrivacyPage::addPause()
{
    m_rows->addSpacing(m_look.px(16));
    addHeading(text::pause, 15, QFont::DemiBold, &Colours::ink);
    addHeading(text::pauseRecording, 15, QFont::Normal, &Colours::ink);
    m_pauseState = new Label(QStringLiteral("pauseState"), 13, &Colours::mute);
    m_pauseState->setWordWrap(true);
    m_rows->addWidget(m_pauseState);
    auto* buttons = new QWidget;
    auto* flow = new FlowLayout(m_look.px(8));
    buttons->setLayout(flow);
    const auto add = [&](const char* name, const Text& label, std::optional<std::chrono::minutes> length) {
        auto* button = new Button(Button::Kind::Normal, QString::fromLatin1(name));
        button->setLabel(m_wording(label));
        button->setAccessibleDescription(m_wording(text::pauseRecording));
        connect(button, &Button::clicked, this, [this, length] { m_recording->pauseFor(length); });
        flow->addWidget(button);
        return button;
    };
    Button* const first = add("pause5Minutes", text::fiveMinutes, std::chrono::minutes(5));
    add("pause1Hour", text::oneHour, std::chrono::hours(1));
    add("pauseOpen", text::untilSwitchedOn, {});
    m_resume = new Button(Button::Kind::Main, QStringLiteral("resume"));
    m_resume->setLabel(m_wording(text::resumeRecording));
    connect(m_resume, &Button::clicked, this, [this, first] {
        if (m_resume->hasFocus())
            first->setFocus(); // else it would jump somewhere when this button goes
        m_recording->setPaused(false);
    });
    flow->addWidget(m_resume);
    m_rows->addWidget(buttons);
    connect(m_recording, &Recording::changed, this, &PrivacyPage::showPause);
    showPause();
}

void PrivacyPage::showNaming()
{
    const QString words = namelessText(*m_recording, m_wording);
    m_nameless->setText(words);
    m_namelessBox->setVisible(!words.isEmpty());
}

void PrivacyPage::showPause()
{
    m_pauseState->setText(recordingText(*m_recording, m_wording));
    m_resume->setVisible(m_recording->isPaused());
}

PrivacyPage::Rows PrivacyPage::rowsNow() const
{
    const recorder::DesktopEntries* const installed = m_icons.entries();
    const auto rowOf = [&](const Exclusion& exclusion) {
        Row row;
        row.exclusion = exclusion;
        for (const HistoryStore::ProgramCount& count : m_counts) {
            if (exclusion.covers(count.program.id)) {
                row.entries += count.entries;
                row.pinned += count.pinned;
            }
        }
        for (const QString& id : exclusion.ids) {
            if (row.iconId.isEmpty() && installed && installed->find(id, {}))
                row.iconId = id;
        }
        return row;
    };
    Rows rows;
    for (const Exclusion& exclusion : m_retention.settings().exclusions()) {
        const Row row = rowOf(exclusion);
        if (exclusion.isKnown() && row.iconId.isEmpty() && row.entries + row.pinned == 0)
            rows.others << exclusion.name;
        else
            rows.list << row;
    }
    QList<PrivacyPageState::Removed> removed = m_state.removed;
    std::ranges::stable_sort(removed, {}, &PrivacyPageState::Removed::place);
    for (const auto& [exclusion, place] : std::as_const(removed)) {
        Row row = rowOf(exclusion);
        row.isRemoved = true;
        rows.list.insert(std::min(place, rows.list.size()), row);
    }
    return rows;
}

void PrivacyPage::showRows()
{
    // What is excluded again, perhaps from the dialog, need not be offered any more.
    const QList<Exclusion> exclusions = m_retention.settings().exclusions();
    m_state.removed.removeIf([&](const PrivacyPageState::Removed& removed) {
        return std::ranges::any_of(exclusions, [&](const Exclusion& exclusion) { return exclusion.ids.first() == removed.exclusion.ids.first(); });
    });
    const Rows rows = rowsNow();
    if (m_programList && rows == m_shown)
        return;
    m_shown = rows;
    const QWidget* const focused = QApplication::focusWidget();
    const bool hadFocus = m_programList && focused && m_programList->isAncestorOf(focused);
    const QString focusedName = hadFocus ? focused->objectName() : QString();

    QWidget* const before = std::exchange(m_programList, new QWidget);
    auto* list = new QVBoxLayout(m_programList);
    list->setContentsMargins(0, 0, 0, 0);
    list->setSpacing(m_look.px(6));
    for (const Row& row : rows.list) {
        list->addWidget(widgetOf(row));
        auto* line = new Area(&Colours::line);
        line->setFixedHeight(1);
        list->addWidget(line);
    }
    if (!rows.others.isEmpty()) {
        auto* others = new Label(QStringLiteral("otherManagers"), 13, &Colours::mute);
        others->setText(m_wording(text::otherExclusions, rows.others.join(QStringLiteral(", "))));
        others->setWordWrap(true);
        list->addWidget(others);
    }
    m_programs->addWidget(m_programList);
    applyLook(m_programList, m_look);
    m_programList->show();
    arrangeFocus();
    if (hadFocus) {
        // The row stays under the focus, although another button is in it now.
        const QString id = focusedName.section(u':', 1);
        QWidget* next = m_programList->findChild<QWidget*>(focusedName);
        for (const char* what : {"putBack:", "remove:"}) {
            if (!next)
                next = m_programList->findChild<QWidget*>(QLatin1StringView(what) + id);
        }
        (next ? next : m_add)->setFocus(Qt::OtherFocusReason);
    }
    if (before) {
        before->hide();
        before->setParent(nullptr); // a button in it may just be telling of its click
        before->deleteLater();
    }
}

void PrivacyPage::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    arrangeFocus(); // the order from before may be lost when the page gets into its window
}

// New widgets come last. The keyboard is to go through the page in the order seen.
void PrivacyPage::arrangeFocus()
{
    QList<Button*> buttons = m_programList->findChildren<Button*>();
    for (Button* button : findChildren<Button*>()) {
        if (!m_programList->isAncestorOf(button) && button->window() == window()) // not those of a dialog
            buttons << button;
    }
    for (qsizetype i = 1; i < buttons.size(); ++i)
        setTabOrder(buttons[i - 1], buttons[i]);
}

QWidget* PrivacyPage::widgetOf(const Row& row)
{
    const Exclusion& exclusion = row.exclusion;
    const QString name = inSentence(exclusion.name);
    auto* widget = new QWidget;
    auto* columns = new QHBoxLayout(widget);
    columns->setContentsMargins(0, m_look.px(4), 0, m_look.px(4));
    columns->setSpacing(m_look.px(12));
    auto* icon = new ProgramSymbol(QStringLiteral("icon"), m_icons, 24);
    columns->addWidget(icon, 0, Qt::AlignVCenter); // first, or it would be a window of its own for a moment
    icon->show(Program{row.iconId.isEmpty() ? exclusion.ids.first() : row.iconId, exclusion.name}, exclusion.name);
    auto* words = new QVBoxLayout;
    words->setSpacing(m_look.px(2));
    auto* title = new Label(QStringLiteral("program"), 15, &Colours::ink);
    title->setText(row.isRemoved ? m_wording(text::recordedAgain, name) : exclusion.name);
    words->addWidget(title);
    if (row.isRemoved) {
        title->setWordWrap(true);
        columns->addLayout(words, 1);
        auto* back = new Button(Button::Kind::Normal, nameOf("putBack:", exclusion));
        back->setLabel(m_wording(text::putBack));
        back->setAccessibleDescription(exclusion.name);
        connect(back, &Button::clicked, this, [this, exclusion] { putBack(exclusion); });
        columns->addWidget(back);
        return widget;
    }
    title->setOneLine();
    auto* origin = new Label(QStringLiteral("origin"), 13, &Colours::mute);
    origin->setText(m_wording(exclusion.isKnown() ? text::addedAutomatically : text::addedByYou));
    if (row.entries + row.pinned > 0) {
        auto* count = new Label(QStringLiteral("entries"), 13, &Colours::mute);
        count->setText(m_wording(text::entriesOfProgram, m_wording.number(row.entries + row.pinned)));
        count->setWordWrap(true);
        words->addWidget(count);
    }
    columns->addLayout(words, 1);
    if (row.entries > 0) {
        auto* erase = new Button(Button::Kind::Normal, nameOf("delete:", exclusion));
        erase->setLabel(m_wording(text::deleteMore));
        erase->setAccessibleDescription(exclusion.name);
        connect(erase, &Button::clicked, this, [this, exclusion] { askAboutEntries(exclusion); });
        columns->addWidget(erase);
    }
    columns->addWidget(origin);
    auto* cross = new Button(Button::Kind::IconOnly, nameOf("remove:", exclusion));
    cross->setSymbol(Icon::Close);
    cross->setAccessibleName(m_wording(text::removeFromList, name));
    cross->setToolTip(QStringLiteral("<qt>%1</qt>").arg(cross->accessibleName().toHtmlEscaped()));
    connect(cross, &Button::clicked, this, [this, exclusion, place = m_shown.list.indexOf(row)] { remove(exclusion, place); });
    columns->addWidget(cross);
    return widget;
}

void PrivacyPage::remove(const Exclusion& exclusion, qsizetype place)
{
    m_state.removed << PrivacyPageState::Removed{exclusion, place};
    m_retention.settings().include(exclusion);
}

void PrivacyPage::putBack(const Exclusion& exclusion)
{
    m_retention.settings().exclude(exclusion);
}

void PrivacyPage::chooseProgram()
{
    auto* dialog = new ProgramDialog(m_icons, m_retention.service(), m_retention.settings().exclusions(), m_wording, m_look, this);
    connect(dialog, &ProgramDialog::chosen, this, &PrivacyPage::exclude);
    dialog->open();
}

void PrivacyPage::exclude(const Exclusion& exclusion)
{
    m_retention.settings().exclude(exclusion);
    askAboutEntries(exclusion);
}

void PrivacyPage::askAboutEntries(const Exclusion& exclusion)
{
    m_isDeleting = false;
    // The numbers of this moment.
    m_retention.service().programCounts(this, [this, exclusion](const Result<QList<HistoryStore::ProgramCount>>& counts) {
        m_countingTrouble = counts ? std::nullopt : std::optional(counts.error());
        showTrouble();
        if (!counts)
            return;
        QStringList ids = exclusion.ids; // also of copies that still wait
        qint64 entries = 0, pinned = 0;
        for (const HistoryStore::ProgramCount& count : counts.value()) {
            if (!exclusion.covers(count.program.id))
                continue;
            entries += count.entries;
            pinned += count.pinned;
            if (!ids.contains(count.program.id))
                ids << count.program.id;
        }
        m_counts = counts.value();
        showRows();
        if (entries > 0 && !QApplication::activeModalWidget())
            openQuestion(exclusion, ids, entries, pinned);
    });
}

void PrivacyPage::openQuestion(const Exclusion& exclusion, const QStringList& ids, qint64 entries, qint64 pinned)
{
    auto* dialog = new QDialog(this);
    dialog->setFont(m_look.font(15));
    dialog->setObjectName(QStringLiteral("entriesQuestion"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(m_wording(text::remove));
    dialog->setMinimumWidth(m_look.px(460));
    auto* rows = new QVBoxLayout(dialog);
    rows->setContentsMargins(m_look.px(20), m_look.px(20), m_look.px(20), m_look.px(20));
    rows->setSpacing(m_look.px(16));
    new FocusRing(dialog);
    const auto say = [&](const char* name, const QString& words) {
        auto* label = new Label(QString::fromLatin1(name), 15, &Colours::ink);
        label->setWordWrap(true);
        label->setText(words);
        rows->addWidget(label);
    };
    say("question", m_wording(text::deleteEntriesOf, inSentence(exclusion.name), m_wording.number(entries)));
    if (pinned > 0)
        say("pinned", m_wording(text::pinnedOnesStay, m_wording.number(pinned)));
    auto* buttons = new QHBoxLayout;
    buttons->setSpacing(m_look.px(8));
    buttons->addStretch();
    auto* keep = new Button(Button::Kind::Normal, QStringLiteral("cancel"));
    keep->setLabel(m_wording(text::keep));
    auto* erase = new Button(Button::Kind::Warning, QStringLiteral("delete"));
    erase->setLabel(m_wording(text::remove));
    buttons->addWidget(keep);
    buttons->addWidget(erase);
    rows->addLayout(buttons);
    connect(keep, &Button::clicked, dialog, &QDialog::reject);
    connect(erase, &Button::clicked, dialog, &QDialog::accept);
    connect(dialog, &QDialog::accepted, this, [this, ids] {
        HistoryStore::Range range;
        range.programIds = ids;
        m_isDeleting = true;
        m_retention.clear(range);
    });
    applyLook(dialog, m_look);
    keep->setFocus();
    dialog->open();
}

void PrivacyPage::showTrouble()
{
    const std::optional<StoreError> trouble = m_countingTrouble ? m_countingTrouble : m_isDeleting ? m_retention.clearingTrouble() : std::nullopt;
    if (trouble)
        m_entriesFailed->setText(m_wording(m_countingTrouble ? text::readFailed : text::clearingFailed, m_wording(reasonOf(*trouble))));
    m_entriesFailed->setVisible(trouble.has_value());
}

void PrivacyPage::wantCounts()
{
    const std::optional<Overview>& overview = m_retention.overview();
    if (!overview || (overview->total == m_countedTotal && m_retention.savedCopies() == m_countedCopies))
        return;
    if (m_nextCounts.isActive())
        m_areCountsWanted = true;
    else
        askCounts();
}

void PrivacyPage::askCounts()
{
    m_countedTotal = m_retention.overview() ? m_retention.overview()->total : -1;
    m_countedCopies = m_retention.savedCopies();
    m_nextCounts.start();
    m_retention.service().programCounts(this, [this](const Result<QList<HistoryStore::ProgramCount>>& counts) {
        m_counts = counts ? counts.value() : QList<HistoryStore::ProgramCount>();
        showRows();
    });
}

} // namespace clip::app
