#include "notices.hpp"

#include <QApplication>
#include <QBoxLayout>

namespace clip::app {

Notices::Notices(const Wording& wording, QWidget* parent) : QWidget(parent), m_wording(wording)
{
    auto* rows = new QVBoxLayout(this);
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setSpacing(0);
    add(Kind::SetAside, QStringLiteral("setAside"), true, true);
    add(Kind::SettingsSetAside, QStringLiteral("settingsSetAside"), true, true);
    add(Kind::HistoryLarge, QStringLiteral("historyLarge"), false, true);
    add(Kind::DamageFound, QStringLiteral("damageFound"), true, false);
    add(Kind::RecorderGone, QStringLiteral("recorderGone"), true, false);
    add(Kind::Extension, QStringLiteral("extension"), true, false);
    add(Kind::ExtensionOlder, QStringLiteral("extensionOlder"), true, true);
    add(Kind::ProgramsNameless, QStringLiteral("programsNameless"), true, true);
    add(Kind::OtherQt, QStringLiteral("otherQt"), true, true);
    add(Kind::Updated, QStringLiteral("updated"), false, true);
    add(Kind::HotkeysReady, QStringLiteral("hotkeysReady"), false, true);
    add(Kind::HotkeyTaken, QStringLiteral("hotkeyTaken"), true, true);
    add(Kind::PasteRefused, QStringLiteral("pasteRefused"), true, true);
    add(Kind::Unrecorded, QStringLiteral("unrecorded"), true, true);
    add(Kind::CopiedTooOften, QStringLiteral("copiedTooOften"), true, true);
    add(Kind::ReadFailed, QStringLiteral("readFailed"), true, false);
    add(Kind::ChangeFailed, QStringLiteral("changeFailed"), true, true);
    add(Kind::UndoOffer, QStringLiteral("undoOffer"), false, false);
    add(Kind::Copied, QStringLiteral("copied"), false, false);
    add(Kind::Saved, QStringLiteral("saved"), false, true);
    add(Kind::HotkeyHelp, QStringLiteral("hotkeyHelp"), false, true);
    m_wording.onChange(this, [this] {
        for (const auto& [kind, row] : m_rows)
            showWords(row);
    });
}

void Notices::add(Kind kind, const QString& name, bool isWarning, bool canBeDismissed)
{
    Row& row = m_rows[kind];
    row.widget = new Area(isWarning ? &Colours::laterbg : &Colours::accbg);
    row.widget->hide();
    auto* columns = new QHBoxLayout(row.widget);
    setMeasures(columns, {16, 6, 16, 6}, 12);
    if (isWarning)
        columns->addWidget(new Symbol(Icon::Warning, &Colours::later));
    row.message = new Label(name, 14, isWarning ? &Colours::later : &Colours::ink);
    row.message->setWordWrap(true);
    QSizePolicy policy = row.message->sizePolicy();
    policy.setHorizontalPolicy(QSizePolicy::Ignored); // a long name must not make the window wider
    row.message->setSizePolicy(policy);
    row.message->setTextInteractionFlags(Qt::TextSelectableByMouse); // to copy the name of the kept file
    columns->addWidget(row.message, 1);
    row.button = new Button(Button::Kind::Normal, name + QStringLiteral("Button"));
    connect(row.button, &Button::clicked, this, [&row] {
        if (const auto run = row.run)
            run();
    });
    columns->addWidget(row.button);
    if (canBeDismissed) {
        auto* dismiss = new Button(Button::Kind::IconOnly, name + QStringLiteral("Dismiss"));
        dismiss->setSymbol(Icon::Close);
        m_wording.keep(dismiss, [this, dismiss] {
            dismiss->setToolTip(m_wording(text::dismiss));
            dismiss->setAccessibleName(m_wording(text::dismiss));
        });
        connect(dismiss, &Button::clicked, this, [this, kind] {
            hide(kind);
            emit dismissed(kind);
        });
        columns->addWidget(dismiss);
    }
    row.timer = new QTimer(this);
    row.timer->setSingleShot(true);
    connect(row.timer, &QTimer::timeout, this, [this, kind] { hide(kind); });
    layout()->addWidget(row.widget);
}

void Notices::showWords(const Row& row)
{
    if (row.words && !row.widget->isHidden()) {
        row.message->setText(row.words());
        row.button->setLabel(row.label ? m_wording(*row.label) : QString());
    }
}

void Notices::show(Kind kind, const Words& message, const Action& action)
{
    Row& row = m_rows[kind];
    row.words = message;
    row.label = action.label;
    row.button->setKey(action.key);
    row.button->setVisible(action.run != nullptr);
    row.run = action.run;
    row.timer->stop();
    row.widget->show();
    showWords(row);
}

void Notices::showFor(int ms, Kind kind, const QString& message)
{
    Row& row = m_rows[kind];
    row.words = {};
    row.message->setText(message);
    row.button->hide();
    row.run = {};
    row.timer->start(ms);
    row.widget->show();
}

void Notices::hide(Kind kind)
{
    Row& row = m_rows[kind];
    row.timer->stop();
    const bool hadFocus = row.widget->isAncestorOf(QApplication::focusWidget());
    row.widget->hide();
    if (hadFocus)
        emit focusLost();
}

bool Notices::isShown(Kind kind) const
{
    return !m_rows.at(kind).widget->isHidden();
}

} // namespace clip::app
