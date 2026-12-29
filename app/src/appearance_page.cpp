#include "appearance_page.hpp"

#include <QBoxLayout>
#include <QButtonGroup>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>

namespace clip::app {

namespace {

constexpr double cardWidth = 170, leastCardWidth = 120, cardHeight = 92, underCard = 6;

} // namespace

ThemeCard::ThemeCard(const QString& name, Theme theme, const QString& label, const Look& look) : m_theme(theme), m_look(look)
{
    setObjectName(name);
    setText(label);
    setFocusPolicy(Qt::TabFocus);
    QSizePolicy policy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    setSizePolicy(policy);
    setProperty(FocusRing::wanted, true);
}

void ThemeCard::setLook(const Look& look)
{
    m_look = look;
    setMaximumWidth(sizeHint().width());
    updateGeometry();
    update();
}

QSize ThemeCard::sizeFor(double width) const
{
    const QFontMetrics metrics(m_look.font(15, QFont::DemiBold));
    return {std::max(m_look.px(width), metrics.horizontalAdvance(text()) + 1), m_look.px(cardHeight) + m_look.px(underCard) + metrics.height()};
}

QSize ThemeCard::sizeHint() const { return sizeFor(cardWidth); }
QSize ThemeCard::minimumSizeHint() const { return sizeFor(leastCardWidth); }

void ThemeCard::paintEvent(QPaintEvent*)
{
    // The colours of a theme are the same whatever Clip looks like now.
    const Colours &light = coloursOf(false), &dark = coloursOf(true), &now = m_look.colours();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const double border = isChecked() ? 2 : 1;
    const QRectF card = QRectF(0, 0, width(), m_look.px(cardHeight)).adjusted(border / 2, border / 2, -border / 2, -border / 2);
    QPainterPath shape;
    shape.addRoundedRect(card, m_look.px(8), m_look.px(8));
    painter.fillPath(shape, m_theme == Theme::Dark ? dark.win : light.win);
    if (m_theme == Theme::System) {
        painter.save();
        painter.setClipRect(QRectF(width() / 2.0, 0, width(), card.bottom()));
        painter.fillPath(shape, dark.win);
        painter.restore();
    }
    painter.setPen(Qt::NoPen);
    const QColor lines(m_theme == Theme::Dark ? 0x4a5a54 : m_theme == Theme::Light ? 0xc3cdc9 : 0x93a39d);
    const double left = m_look.px(12), inside = width() - 2 * left;
    double top = m_look.px(12);
    for (const auto& [part, height] : {std::pair(1.0, 10), std::pair(0.8, 8), std::pair(0.6, 8)}) {
        painter.setBrush(part < 1 ? lines : m_theme == Theme::Dark ? dark.acc : light.acc);
        painter.drawRoundedRect(QRectF(left, top, inside * part, m_look.px(height)), m_look.px(3), m_look.px(3));
        top += m_look.px(height) + m_look.px(8);
    }
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(isChecked() ? now.acc : now.line, border));
    painter.drawPath(shape);
    painter.setPen(now.ink);
    painter.setFont(m_look.font(15, isChecked() ? QFont::DemiBold : QFont::Normal));
    painter.drawText(rect().adjusted(0, m_look.px(cardHeight) + m_look.px(underCard), 0, 0), Qt::AlignLeft | Qt::AlignTop, text());
}

AppearancePage::AppearancePage(Settings& settings, const Wording& wording, const Look& look)
    : m_settings(settings), m_wording(wording), m_look(look), m_rows(new QVBoxLayout(this))
{
    m_rows->setContentsMargins(m_look.px(30), m_look.px(26), m_look.px(30), m_look.px(26));
    m_rows->setSpacing(m_look.px(8));
    addLabel({}, m_wording(text::appearancePage), 22, &Colours::ink, QFont::DemiBold);
    addLabel({}, m_wording(text::appearancePageHint), 15, &Colours::mute);
    m_notSaved = addLabel(QStringLiteral("notSaved"), m_wording(text::settingsNotSaved), 14, &Colours::later);
    m_rows->addSpacing(m_look.px(12));
    addLabel({}, m_wording(text::theme), 15, &Colours::ink, QFont::DemiBold);
    addThemes();
    m_rows->addSpacing(m_look.px(8));

    addChoice<LanguageChoice>("language", text::languageSetting, &Appearance::language,
                              {{LanguageChoice::System, m_wording(text::asInSystem)},
                               {LanguageChoice::Russian, QStringLiteral("Русский")}, // for those who do not know the other one
                               {LanguageChoice::English, QStringLiteral("English")}});
    addChoice<TextSize>("textSize", text::textSizeSetting, &Appearance::textSize,
                        {{TextSize::Small, m_wording(text::textSmall)}, {TextSize::Normal, m_wording(text::textNormal)}, {TextSize::Large, m_wording(text::textLarge)}});
    addChoice<Density>("density", text::densitySetting, &Appearance::density,
                       {{Density::Spacious, m_wording(text::densitySpacious)}, {Density::Compact, m_wording(text::densityCompact)}});
    QList<std::pair<int, QString>> numbers;
    for (const int number : {12, 32, 64, 100})
        numbers << std::pair(number, m_wording.number(number));
    addChoice<int>("quickEntries", text::quickEntriesSetting, &Appearance::quickEntries, numbers);
    addSwitch("rowDetails", text::showRowDetails, &Appearance::hasRowDetails);
    addSwitch("showPreview", text::showPreviewPane, &Appearance::hasPreview);
    m_rows->addStretch();

    connect(&m_settings, &Settings::changed, this, &AppearancePage::show);
    connect(&m_settings, &Settings::saveFailed, this, &AppearancePage::show);
    show();
}

Label* AppearancePage::addLabel(const QString& name, const QString& words, double size, QColor Colours::* colour, QFont::Weight weight)
{
    auto* label = new Label(name, size, colour, weight);
    label->setText(words);
    label->setWordWrap(true);
    m_rows->addWidget(label);
    return label;
}

void AppearancePage::addThemes()
{
    auto* cards = new QHBoxLayout;
    cards->setSpacing(m_look.px(18));
    auto* group = new QButtonGroup(this); // Tab reaches the chosen one, the arrow keys choose
    const auto add = [&](const char* name, Theme theme, const Text& label) {
        auto* card = new ThemeCard(QString::fromLatin1(name), theme, m_wording(label), m_look);
        card->setAccessibleName(m_wording(text::settingAndChoice, m_wording(text::theme), m_wording(label)));
        group->addButton(card);
        cards->addWidget(card, 1);
        connect(card, &QRadioButton::clicked, this, [this, theme] { change([theme](Appearance& appearance) { appearance.theme = theme; }); });
        m_controls << [card, theme](const Appearance& appearance) {
            if (appearance.theme == theme)
                card->setChecked(true);
        };
    };
    add("themeSystem", Theme::System, text::asInSystem);
    add("themeLight", Theme::Light, text::themeLight);
    add("themeDark", Theme::Dark, text::themeDark);
    cards->addStretch(0);
    m_rows->addLayout(cards);
}

void AppearancePage::addRow(const Text& title, QWidget* control)
{
    auto* columns = new QHBoxLayout;
    columns->setSpacing(m_look.px(16));
    auto* label = new Label({}, 15, &Colours::ink);
    label->setText(m_wording(title));
    label->setWordWrap(true);
    columns->addWidget(label, 1);
    columns->addWidget(control, 0, Qt::AlignVCenter);
    columns->addStrut(m_look.px(36)); // rows with a switch are as high as the others
    m_rows->addLayout(columns);
    auto* line = new Area(&Colours::line);
    line->setFixedHeight(1);
    m_rows->addWidget(line);
}

template <class T>
void AppearancePage::addChoice(const char* name, const Text& title, T Appearance::* setting, const QList<std::pair<T, QString>>& choices)
{
    auto* button = new Button(Button::Kind::Normal, QString::fromLatin1(name));
    button->setTrailingSymbol(Icon::Chevron);
    button->setWidth(210);
    addRow(title, button);
    m_controls << [this, button, &title, setting, choices](const Appearance& appearance) {
        const auto chosen = std::ranges::find(choices, appearance.*setting, &std::pair<T, QString>::first);
        if (chosen == choices.end())
            return;
        button->setLabel(chosen->second);
        button->setAccessibleName(m_wording(text::settingAndChoice, m_wording(title), chosen->second));
    };
    connect(button, &Button::clicked, this, [this, button, setting, choices] {
        auto* menu = new QMenu(this);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        for (const auto& [value, label] : choices) {
            QAction* const action = menu->addAction(label, this, [this, setting, value] {
                change([setting, value](Appearance& appearance) { appearance.*setting = value; });
            });
            action->setCheckable(true);
            action->setChecked(m_settings.appearance().*setting == value);
            if (action->isChecked())
                menu->setActiveAction(action);
        }
        menu->popup(button->mapToGlobal(QPoint(0, button->height() + m_look.px(4))));
    });
}

void AppearancePage::addSwitch(const char* name, const Text& title, bool Appearance::* setting)
{
    auto* control = new Switch(QString::fromLatin1(name));
    addRow(title, control);
    m_controls << [this, control, &title, setting](const Appearance& appearance) {
        const bool isOn = appearance.*setting;
        control->setChecked(isOn);
        control->setAccessibleName(m_wording(text::settingAndChoice, m_wording(title), m_wording(isOn ? text::switchedOn : text::switchedOff)));
    };
    connect(control, &Switch::clicked, this, [this, setting](bool on) { change([setting, on](Appearance& appearance) { appearance.*setting = on; }); });
}

void AppearancePage::change(const std::function<void(Appearance&)>& how)
{
    Appearance appearance = m_settings.appearance();
    how(appearance);
    m_settings.setAppearance(appearance);
}

void AppearancePage::show()
{
    m_notSaved->setVisible(m_settings.isSaveFailing());
    for (const auto& control : std::as_const(m_controls))
        control(m_settings.appearance());
}

} // namespace clip::app
