#include "general_page.hpp"
#include "recording_text.hpp"

#include <QBoxLayout>
#include <QEvent>
#include <QMenu>
#include <QPainter>

namespace clip::app {

namespace {

// The rounded area behind the facts.
class Panel : public QWidget, public Themed {
public:
    explicit Panel(const Look& look) : m_look(look) {}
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
        painter.setBrush(m_look.colours().accbg);
        painter.drawRoundedRect(rect(), m_look.px(8), m_look.px(8));
    }

private:
    Look m_look;
};

void say(Label* label, const QString& words)
{
    if (label->text() != words)
        label->setText(words);
    label->setVisible(!words.isEmpty());
}

} // namespace

QString desktopName(const QByteArray& current, bool isWayland)
{
    const QList<QByteArray> names = current.split(':');
    const QString name = names.contains("KDE") ? QStringLiteral("KDE Plasma") : names.contains("GNOME") ? QStringLiteral("GNOME")
                                                                                                       : QString::fromUtf8(names.first());
    const QString system = isWayland ? QStringLiteral("Wayland") : QStringLiteral("X11");
    return name.isEmpty() ? system : name + QStringLiteral(", ") + system;
}

GeneralPage::GeneralPage(const Sources& sources, const Wording& wording, const Look& look)
    : m_sources(sources), m_wording(wording), m_look(look), m_rows(new QVBoxLayout(this))
{
    m_rows->setContentsMargins(m_look.px(30), m_look.px(26), m_look.px(30), m_look.px(26));
    m_rows->setSpacing(m_look.px(8));
    addHeading(text::generalPage, 22, QFont::DemiBold, &Colours::ink);
    addHeading(text::generalPageHint, 15, QFont::Normal, &Colours::mute);
    m_notSaved = addLine("notSaved");

    m_rows->addSpacing(m_look.px(12));
    addHeading(text::startGroup, 15, QFont::DemiBold, &Colours::ink);
    m_autostart = makeSwitch("autostart", text::startAtLogin);
    m_autostartHint = addRow(text::startAtLogin, "autostartHint", m_autostart);
    connect(m_autostart, &Switch::clicked, this, &GeneralPage::switchAutostart);
    m_autostartFailed = addLine("autostartFailed");
    m_trayIcon = makeSwitch("trayIcon", text::showTrayIcon);
    m_ways = addRow(text::showTrayIcon, "trayWays", m_trayIcon);
    connect(m_trayIcon, &Switch::clicked, this, [this](bool on) { change([on](General& general) { general.hasTray = on; }); });

    m_rows->addSpacing(m_look.px(16));
    addHeading(text::pasteGroup, 15, QFont::DemiBold, &Colours::ink);
    m_choice = new Button(Button::Kind::Normal, QStringLiteral("choice"));
    m_choice->setTrailingSymbol(Icon::Chevron);
    m_choice->setWidth(210);
    m_choice->setAccessibleDescription(m_wording(text::afterChoosing));
    connect(m_choice, &Button::clicked, this, &GeneralPage::openChoices);
    m_choiceHint = addRow(text::afterChoosing, "choiceHint", m_choice);
    m_formatting = makeSwitch("formatting", text::plainByDefault);
    say(addRow(text::plainByDefault, "formattingHint", m_formatting), m_wording(text::plainByDefaultHint));
    connect(m_formatting, &Switch::clicked, this, [this](bool on) { change([on](General& general) { general.choosing.isPlain = on; }); });

    m_rows->addSpacing(m_look.px(16));
    addFacts();
    m_rows->addStretch();

    connect(&m_sources.settings, &Settings::changed, this, &GeneralPage::show);
    connect(&m_sources.settings, &Settings::saveFailed, this, &GeneralPage::show);
    connect(&m_sources.hotkeys, &Hotkeys::changed, this, &GeneralPage::show);
    connect(&m_sources.paste, &PasteDesktop::changed, this, &GeneralPage::show);
    if (m_sources.recording)
        connect(m_sources.recording, &Recording::changed, this, &GeneralPage::show);
    show();
}

void GeneralPage::addHeading(const Text& words, double size, QFont::Weight weight, QColor Colours::* colour)
{
    auto* label = new Label({}, size, colour, weight);
    label->setText(m_wording(words));
    label->setWordWrap(true);
    m_rows->addWidget(label);
}

Label* GeneralPage::addRow(const Text& title, const char* hintName, QWidget* control)
{
    auto* titleLabel = new Label({}, 15, &Colours::ink);
    titleLabel->setText(m_wording(title));
    auto* hint = new Label(QString::fromLatin1(hintName), 13, &Colours::mute);
    auto* columns = new QHBoxLayout;
    columns->setSpacing(m_look.px(16));
    auto* words = new QVBoxLayout;
    words->setSpacing(m_look.px(2));
    for (Label* label : {titleLabel, hint}) {
        label->setWordWrap(true);
        words->addWidget(label);
    }
    columns->addLayout(words, 1);
    columns->addWidget(control, 0, Qt::AlignVCenter);
    columns->addStrut(m_look.px(36)); // rows with a switch are as high as the others
    m_rows->addLayout(columns);
    auto* line = new Area(&Colours::line);
    line->setFixedHeight(1);
    m_rows->addWidget(line);
    return hint;
}

Label* GeneralPage::addLine(const char* name)
{
    auto* label = new Label(QString::fromLatin1(name), 14, &Colours::later);
    label->setWordWrap(true);
    m_rows->addWidget(label);
    return label;
}

Switch* GeneralPage::makeSwitch(const char* name, const Text& title)
{
    auto* control = new Switch(QString::fromLatin1(name));
    control->setAccessibleName(m_wording(title));
    return control;
}

void GeneralPage::addFacts()
{
    addHeading(text::factsGroup, 15, QFont::DemiBold, &Colours::ink);
    auto* panel = new Panel(m_look);
    auto* columns = new QHBoxLayout(panel);
    columns->setContentsMargins(m_look.px(14), m_look.px(12), m_look.px(14), m_look.px(12));
    columns->setSpacing(m_look.px(12));
    columns->addWidget(new Symbol(Icon::Shield, &Colours::ink), 0, Qt::AlignTop);
    auto* rows = new QVBoxLayout;
    columns->addLayout(rows, 1);
    rows->setSpacing(m_look.px(4));
    const auto add = [&](const char* name, QFont::Weight weight) {
        auto* label = new Label(QString::fromLatin1(name), 14, &Colours::ink, weight);
        label->setWordWrap(true);
        rows->addWidget(label);
        return label;
    };
    add("desktop", QFont::DemiBold)->setText(m_sources.desktop);
    m_recordingFact = add("recordingFact", QFont::Normal);
    m_hotkeysFact = add("hotkeysFact", QFont::Normal);
    m_pasteFact = add("pasteFact", QFont::Normal);
    m_rows->addWidget(panel);
}

bool GeneralPage::event(QEvent* event)
{
    if (event->type() == QEvent::WindowActivate || event->type() == QEvent::Show)
        show(); // the desktop's own settings may have changed the autostart
    return QWidget::event(event);
}

void GeneralPage::change(const std::function<void(General&)>& how)
{
    General general = m_sources.settings.general();
    how(general);
    m_sources.settings.setGeneral(general);
}

void GeneralPage::switchAutostart(bool on)
{
    m_failure = m_sources.autostart.set(on);
    show();
}

void GeneralPage::openChoices()
{
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    for (const bool pastes : {true, false}) {
        QAction* const action = menu->addAction(m_wording(pastes ? text::pasteAtOnce : text::onlyCopy), this,
                                                [this, pastes] { change([pastes](General& general) { general.choosing.pastes = pastes; }); });
        action->setCheckable(true);
        action->setChecked(pastes == m_sources.settings.general().choosing.pastes);
        if (action->isChecked())
            menu->setActiveAction(action);
    }
    menu->popup(m_choice->mapToGlobal(QPoint(0, m_choice->height() + m_look.px(4))));
}

void GeneralPage::show()
{
    const General general = m_sources.settings.general();
    const Autostart::State state = m_sources.autostart.state();
    say(m_notSaved, m_sources.settings.isSaveFailing() ? m_wording(text::settingsNotSaved) : QString());
    m_autostart->setEnabled(state != Autostart::State::Missing);
    m_autostart->setChecked(state == Autostart::State::On);
    say(m_autostartHint, state == Autostart::State::Missing ? m_wording(text::noAutostartEntry) : QString());
    say(m_autostartFailed, m_failure ? m_wording(text::autostartFailed, *m_failure) : QString());
    m_trayIcon->setChecked(general.hasTray);
    say(m_ways, waysWithoutIcon());
    if (const QString label = m_wording(general.choosing.pastes ? text::pasteAtOnce : text::onlyCopy); m_choice->text() != label)
        m_choice->setLabel(label);
    say(m_choiceHint, m_wording(general.choosing.pastes ? text::pasteAtOnceHint : text::onlyCopyHint));
    m_formatting->setChecked(general.choosing.isPlain);
    say(m_recordingFact, recordingFact());
    say(m_hotkeysFact, hotkeysFact());
    say(m_pasteFact, pasteFact());
}

QString GeneralPage::waysWithoutIcon() const
{
    const auto keysOf = [this](Function function) { return m_sources.hotkeys.state(function).works.toString(QKeySequence::NativeText); };
    const QString history = keysOf(Function::History), quick = keysOf(Function::Quick);
    QStringList sentences{!history.isEmpty() ? m_wording(text::waysByHotkey, history)
                          : !quick.isEmpty() ? m_wording(text::waysByQuickHotkey, quick)
                                             : m_wording(text::waysByMenu),
                          m_wording(text::waysInWindow)};
    if (m_sources.isGnome)
        sentences << m_wording(text::iconOnGnome);
    return sentences.join(u' ');
}

QString GeneralPage::recordingFact() const
{
    const Recording* const recording = m_sources.recording;
    switch (recording ? recording->state() : Recording::State::On) {
    case Recording::State::On: return m_wording(text::recordingFactOn);
    case Recording::State::Paused:
        if (const std::optional<QDateTime> end = recording->pausedUntil())
            return m_wording(text::recordingFactPausedUntil, m_wording.time(*end));
        return m_wording(text::recordingFactPaused);
    case Recording::State::Starting: return m_wording(text::recordingFactStarts);
    case Recording::State::NotWorking: return m_wording(text::recordingFactFails, recordingTrouble(*recording, m_wording));
    case Recording::State::Unsupported: break;
    }
    return m_wording(text::recordingFactUnsupported);
}

GeneralPage::Extension GeneralPage::extension() const
{
    if (m_sources.hotkeys.kind() != Hotkeys::Kind::Gnome || !m_sources.recording)
        return Extension::NotNeeded;
    if (const auto reason = m_sources.recording->extensionTrouble()) {
        switch (reason->trouble) {
        case GnomeExtension::Trouble::Missing:
        case GnomeExtension::Trouble::Off:
        case GnomeExtension::Trouble::AllOff: return Extension::Missing;
        case GnomeExtension::Trouble::New:
        case GnomeExtension::Trouble::Updated:
        case GnomeExtension::Trouble::Error: return Extension::AfterLogin;
        case GnomeExtension::Trouble::Version: return Extension::AfterUpdate;
        }
    }
    return m_sources.recording->isExtensionOlder() ? Extension::AfterLogin : Extension::Works;
}

QString GeneralPage::hotkeysFact() const
{
    if (m_sources.hotkeys.kind() == Hotkeys::Kind::None)
        return m_wording(text::hotkeysFactUnsupported);
    QStringList taken;
    bool isSomeSet = false;
    for (const Function function : {Function::Quick, Function::History}) {
        const HotkeyState state = m_sources.hotkeys.state(function);
        isSomeSet = isSomeSet || !state.works.isEmpty();
        if (state.isTaken)
            taken << defaultHotkey(function).toString(QKeySequence::NativeText);
    }
    if (!taken.isEmpty())
        return m_wording(text::hotkeysFactTaken, taken.join(QStringLiteral(", ")));
    if (isSomeSet)
        return m_wording(text::hotkeysFactOn);
    switch (extension()) {
    case Extension::Missing: return m_wording(text::hotkeysFactExtension);
    case Extension::AfterLogin: return m_wording(text::hotkeysFactNewLogin);
    case Extension::AfterUpdate: return m_wording(text::hotkeysFactUpdate);
    case Extension::Works: return m_wording(text::hotkeysFactPending); // nobody can give them up on GNOME
    case Extension::NotNeeded: break;
    }
    return m_wording(text::hotkeysFactNone);
}

QString GeneralPage::pasteFact() const
{
    const PasteDesktop::Access access = m_sources.paste.access();
    if (access != PasteDesktop::Access::Ready) {
        switch (extension()) {
        case Extension::Missing: return m_wording(text::pasteFactExtension);
        case Extension::AfterLogin: return m_wording(text::pasteFactNewLogin);
        case Extension::AfterUpdate: return m_wording(text::pasteFactUpdate);
        case Extension::Works: return m_wording(text::pasteFactPending);
        case Extension::NotNeeded: break;
        }
    }
    switch (access) {
    case PasteDesktop::Access::Ready: return m_wording(text::pasteFactOn);
    case PasteDesktop::Access::Pending: return m_wording(text::pasteFactPending);
    case PasteDesktop::Access::Refused: return m_wording(text::pasteFactRefused);
    case PasteDesktop::Access::None: break;
    }
    return m_wording(m_sources.isPlasmaWayland ? text::pasteFactPackage : text::pasteFactUnsupported);
}

} // namespace clip::app
