#include "hotkeys_page.hpp"
#include "choosing.hpp"
#include "hotkey_field.hpp"

#include <QBoxLayout>

#include <utility>

namespace clip::app {

namespace {

void say(Label* label, const QString& words)
{
    if (label->text() != words)
        label->setText(words);
    label->setVisible(!words.isEmpty());
}

QString idOf(Function function)
{
    switch (function) {
    case Function::Quick: return QStringLiteral("quick");
    case Function::History: return QStringLiteral("history");
    case Function::Plain: return QStringLiteral("plain");
    case Function::Pause: return QStringLiteral("pause");
    }
    Q_UNREACHABLE_RETURN({});
}

} // namespace

HotkeysPage::HotkeysPage(HotkeysPageState& state, Hotkeys& hotkeys, const Settings& settings, const Wording& wording, const Look& look)
    : m_state(state), m_hotkeys(hotkeys), m_settings(settings), m_wording(wording), m_look(look), m_rows(new QVBoxLayout(this))
{
    setObjectName(QStringLiteral("hotkeysPage"));
    m_rows->setContentsMargins(m_look.px(30), m_look.px(26), m_look.px(30), m_look.px(26));
    m_rows->setSpacing(m_look.px(8));
    addHeading(text::hotkeysPage, 22, QFont::DemiBold, &Colours::ink);
    addHeading(text::hotkeysPageHint, 15, QFont::Normal, &Colours::mute);
    m_notSaved = addLine("notSaved", &Colours::later);
    m_impossible = addLine("impossible", &Colours::later);

    m_rows->addSpacing(m_look.px(12));
    addHeading(text::hotkeysGroup, 15, QFont::DemiBold, &Colours::ink);
    for (const Function function : m_hotkeys.functions())
        addRow(function);
    m_allToDefault = new Button(Button::Kind::Normal, QStringLiteral("allToDefault"));
    m_allToDefault->setLabel(m_wording(text::hotkeysToDefault));
    connect(m_allToDefault, &Button::clicked, this, [this] {
        Combinations wanted;
        for (const auto& [function, row] : m_functions)
            wanted[function] = defaultHotkey(function);
        change(wanted);
    });
    m_rows->addWidget(m_allToDefault, 0, Qt::AlignLeft);
    m_plain = addLine("plainOnGnome", &Colours::ink);
    addBox();
    addKeysInWindow();
    m_rows->addStretch();

    connect(&m_hotkeys, &Hotkeys::changed, this, &HotkeysPage::show);
    connect(&m_settings, &Settings::changed, this, &HotkeysPage::show);
    connect(&m_settings, &Settings::saveFailed, this, &HotkeysPage::show);
    show();
}

void HotkeysPage::addHeading(const Text& words, double size, QFont::Weight weight, QColor Colours::* colour)
{
    auto* label = new Label({}, size, colour, weight);
    label->setText(m_wording(words));
    label->setWordWrap(true);
    m_rows->addWidget(label);
}

Label* HotkeysPage::addLine(const char* name, QColor Colours::* colour)
{
    auto* label = new Label(QString::fromLatin1(name), 14, colour);
    label->setWordWrap(true);
    m_rows->addWidget(label);
    return label;
}

void HotkeysPage::addRow(Function function)
{
    const QString id = idOf(function), name = nameOf(function, m_wording);
    Row row{.whole = new QWidget, .toDefault = new Button(Button::Kind::IconOnly, id + QStringLiteral("ToDefault")),
            .field = new HotkeyField(id + QStringLiteral("Keys"), m_wording, [hotkeys = QPointer(&m_hotkeys)](QWidget* field) {
                return std::make_unique<ShortcutHold>(field, hotkeys->kind(), [hotkeys](bool isResting) {
                    if (hotkeys)
                        hotkeys->rest(isResting);
                });
            }),
            .reason = new Label(id + QStringLiteral("Reason"), 14, &Colours::later)};
    auto* lines = new QVBoxLayout(row.whole);
    lines->setContentsMargins(0, 0, 0, 0);
    lines->setSpacing(m_look.px(4));
    auto* columns = new QHBoxLayout;
    columns->setSpacing(m_look.px(10));
    auto* words = new QVBoxLayout;
    words->setSpacing(m_look.px(2));
    const auto add = [&](const QString& what, double size, QColor Colours::* colour) {
        auto* label = new Label({}, size, colour);
        label->setText(what);
        label->setWordWrap(true);
        words->addWidget(label);
    };
    add(name, 15, &Colours::ink);
    if (function == Function::Quick)
        add(m_wording(text::quickPasteHint), 13, &Colours::mute);
    columns->addLayout(words, 1);
    row.toDefault->setSymbol(Icon::Back);
    connect(row.toDefault, &Button::clicked, this, [this, function] { change({{function, defaultHotkey(function)}}); });
    columns->addWidget(row.toDefault, 0, Qt::AlignVCenter);
    row.field->setPurpose(name);
    connect(row.field, &HotkeyField::refused, this, [this, function](Refusal refusal, const QString& keys) {
        m_state.failed[function] = {keys, refusal, m_hotkeys.state(function).wanted};
        show();
    });
    connect(row.field, &HotkeyField::chosen, this, [this, function](const QKeySequence& keys) { change({{function, keys}}); });
    connect(row.field, &HotkeyField::ended, this, &HotkeysPage::show); // it has forgotten its description
    columns->addWidget(row.field, 0, Qt::AlignVCenter);
    lines->addLayout(columns);
    row.reason->setWordWrap(true);
    lines->addWidget(row.reason);
    m_rows->addWidget(row.whole);
    auto* line = new Area(&Colours::line);
    line->setFixedHeight(1);
    m_rows->addWidget(line);
    m_functions.emplace(function, row);
}

void HotkeysPage::addBox()
{
    const Hotkeys::Kind kind = m_hotkeys.kind();
    if (kind != Hotkeys::Kind::Plasma && kind != Hotkeys::Kind::Gnome)
        return;
    m_box = new Panel(m_look);
    auto* columns = new QHBoxLayout(m_box);
    columns->setContentsMargins(m_look.px(14), m_look.px(12), m_look.px(14), m_look.px(12));
    columns->setSpacing(m_look.px(12));
    columns->addWidget(new Symbol(Icon::Key, &Colours::ink), 0, Qt::AlignTop);
    auto* words = new Label(QStringLiteral("whereElse"), 14, &Colours::ink);
    words->setText(m_wording(kind == Hotkeys::Kind::Plasma ? text::hotkeysOnPlasma : text::hotkeysOnGnome));
    words->setWordWrap(true);
    columns->addWidget(words, 1);
    m_rows->addWidget(m_box);
}

void HotkeysPage::addKeysInWindow()
{
    m_rows->addSpacing(m_look.px(16));
    addHeading(text::hotkeysInWindow, 15, QFont::DemiBold, &Colours::ink);
    m_enter = addKey("enterDoes", QStringLiteral("Enter"));
    m_shiftEnter = addKey("shiftEnterDoes", QStringLiteral("Shift+Enter"));
    addKey("pinDoes", QStringLiteral("Ctrl+P"))->setText(m_wording(text::pin));
}

Label* HotkeysPage::addKey(const char* name, const QString& key)
{
    auto* columns = new QHBoxLayout;
    columns->setSpacing(m_look.px(16));
    auto* does = new Label(QString::fromLatin1(name), 15, &Colours::ink);
    does->setWordWrap(true);
    columns->addWidget(does, 1);
    columns->addWidget(new KeyCap(key), 0, Qt::AlignVCenter);
    columns->addStrut(m_look.px(36)); // as high as the rows above
    m_rows->addLayout(columns);
    auto* line = new Area(&Colours::line);
    line->setFixedHeight(1);
    m_rows->addWidget(line);
    return does;
}

void HotkeysPage::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    m_hotkeys.askAgain();
}

void HotkeysPage::change(const Combinations& wanted)
{
    QMap<Function, int> attempts;
    for (const Function function : wanted.keys())
        attempts[function] = ++m_functions.at(function).attempts;
    // The page may be gone when the answer comes, and with it what it would be written into.
    m_hotkeys.change(wanted, [page = QPointer(this), wanted, attempts](const Refusals& refusals) {
        if (!page)
            return;
        for (const auto& [function, keys] : wanted.asKeyValueRange()) {
            if (refusals.contains(function))
                page->m_state.failed[function] = {hotkeyText(keys), refusals[function], page->m_hotkeys.state(function).wanted};
            else
                page->m_state.failed.remove(function);
        }
        page->show();
        for (const auto& [function, attempt] : attempts.asKeyValueRange()) {
            const Row& row = page->m_functions.at(function);
            if (attempt == row.attempts) // else the field waits for the answer to a later one
                row.field->answer(!refusals.contains(function));
        }
    });
}

// Whose function has got another combination since, or that failed because of another function that has given it up.
void HotkeysPage::forgetOldAttempts()
{
    m_state.failed.removeIf([this](QMap<Function, HotkeysPageState::Attempt>::iterator one) {
        const auto* refused = std::get_if<Refused>(&one->reason);
        return m_hotkeys.state(one.key()).wanted != one->present
            || (refused && refused->holder && hotkeyText(m_hotkeys.state(*refused->holder).wanted) != one->keys);
    });
}

void HotkeysPage::show()
{
    forgetOldAttempts();
    const bool canBeSet = m_hotkeys.canBeSet();
    say(m_notSaved, m_settings.isSaveFailing() ? m_wording(text::settingsNotSaved) : QString());
    const bool isGnome = m_hotkeys.kind() == Hotkeys::Kind::Gnome;
    if (canBeSet)
        say(m_impossible, {});
    else if (m_hotkeys.kind() == Hotkeys::Kind::Plasma)
        say(m_impossible, m_wording(text::hotkeysPlasmaSilent));
    else
        say(m_impossible, m_wording(isGnome ? text::hotkeysNeedExtension : text::hotkeysImpossible, QStringLiteral("clip --quick")));
    bool isSomeChanged = false;
    for (const auto& [function, row] : m_functions) {
        const HotkeyState state = m_hotkeys.state(function);
        const QKeySequence usual = defaultHotkey(function);
        const bool isChanged = canBeSet && state.wanted != usual;
        isSomeChanged = isSomeChanged || isChanged;
        row.field->setKeys(state.wanted);
        row.field->setVisible(canBeSet);
        const QString back = usual.isEmpty() ? m_wording(text::hotkeyToNone) : m_wording(text::hotkeyToDefault, hotkeyText(usual));
        row.toDefault->setToolTip(back);
        row.toDefault->setAccessibleName(nameOf(function, m_wording) + QStringLiteral(": ") + back);
        if (!isChanged && row.toDefault->hasFocus())
            row.field->setFocus();
        row.toDefault->setVisible(isChanged);
        const QString reason = canBeSet ? reasonFor(function, state) : QString();
        say(row.reason, reason);
        row.field->setAccessibleDescription(reason);
    }
    if (!isSomeChanged && m_allToDefault->hasFocus())
        m_functions.begin()->second.field->setFocus();
    m_allToDefault->setVisible(isSomeChanged);
    const auto [pastes, isPlain] = m_settings.general().choosing;
    const Text& whole = pastes ? text::pasteChosen : text::copyChosen;
    const Text& plain = pastes ? text::pastePlain : text::copyPlain;
    const Text& formatted = pastes ? text::pasteFormatted : text::copyFormatted;
    say(m_enter, m_wording(isPlain ? plain : whole));
    say(m_shiftEnter, m_wording(isPlain ? formatted : plain));
    say(m_plain, isGnome && canBeSet ? m_wording(text::hotkeyPlainInClip, isPlain ? QStringLiteral("Enter") : QStringLiteral("Shift+Enter")) : QString());
    if (m_box)
        m_box->setVisible(canBeSet);
}

// One at most: the last attempt, else what is the matter with the present one.
QString HotkeysPage::reasonFor(Function function, const HotkeyState& state) const
{
    if (const auto attempt = m_state.failed.constFind(function); attempt != m_state.failed.cend()) {
        if (const auto* refusal = std::get_if<Refusal>(&attempt->reason))
            return refusalText(*refusal, attempt->keys, m_wording);
        const Refused& refused = std::get<Refused>(attempt->reason);
        if (!refused.isTaken)
            return attempt->keys.isEmpty() ? m_wording(text::hotkeyNotRemoved) : m_wording(text::hotkeyFailed, attempt->keys);
        if (refused.holder)
            return m_wording(text::hotkeyOfClip, attempt->keys, nameOf(*refused.holder, m_wording));
        return refused.owner.isEmpty() ? m_wording(text::hotkeyOfOther, attempt->keys)
                                       : m_wording(text::hotkeyOfProgram, attempt->keys, refused.owner, refused.ownerFunction);
    }
    const QString keys = hotkeyText(state.wanted);
    if (state.isTaken) {
        if (state.holder)
            return m_wording(text::hotkeyOfClip, keys, nameOf(*state.holder, m_wording));
        return state.owner.isEmpty() ? m_wording(text::hotkeyTakenNow, keys) : m_wording(text::hotkeyTakenNowBy, keys, state.owner);
    }
    return state.owner.isEmpty() ? QString() : m_wording(text::hotkeyShared, keys, state.owner);
}

} // namespace clip::app
