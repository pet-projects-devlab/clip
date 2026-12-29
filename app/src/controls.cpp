#include "controls.hpp"

#include <QAbstractScrollArea>
#include <QApplication>
#include <QGridLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPainter>

namespace clip::app {

namespace {

const Look& startingLook()
{
    static const Look look(false, QApplication::font());
    return look;
}

constexpr char measures[] = "clipMeasures", leastSize[] = "clipLeastSize"; // properties, as in the mockups

void measure(QLayout* layout, const Look& look)
{
    const QVariant kept = layout->property(measures);
    if (!kept.isValid())
        return;
    const QVariantList values = kept.toList(); // left, top, right, bottom, spacing, vertical spacing
    const auto px = [&](int number) { return look.px(values[number].toDouble()); };
    layout->setContentsMargins(px(0), px(1), px(2), px(3));
    layout->setSpacing(px(4));
    if (auto* grid = qobject_cast<QGridLayout*>(layout); grid && values[5].toDouble() >= 0)
        grid->setVerticalSpacing(px(5));
}

void measure(QWidget* widget, const Look& look)
{
    const QVariant kept = widget->property(leastSize);
    if (!kept.isValid())
        return;
    const QSizeF size = kept.toSizeF();
    if (size.width() > 0)
        widget->setMinimumWidth(look.px(size.width()));
    if (size.height() > 0)
        widget->setMinimumHeight(look.px(size.height()));
}

} // namespace

void setMeasures(QLayout* layout, QMarginsF margins, double spacing, double verticalSpacing)
{
    layout->setProperty(measures, QVariantList{margins.left(), margins.top(), margins.right(), margins.bottom(), spacing, verticalSpacing});
    measure(layout, startingLook());
}

void setLeastSize(QWidget* widget, double width, double height)
{
    widget->setProperty(leastSize, QSizeF(width, height));
    measure(widget, startingLook());
}

void applyLook(QWidget* root, const Look& look)
{
    for (QLayout* layout : root->findChildren<QLayout*>())
        measure(layout, look);
    // A widget may make those in it anew.
    QList<QPointer<QWidget>> widgets{root};
    for (QWidget* widget : root->findChildren<QWidget*>())
        widgets << widget;
    for (const QPointer<QWidget>& widget : widgets) {
        if (!widget)
            continue;
        measure(widget, look);
        if (auto* themed = dynamic_cast<Themed*>(widget.data()))
            themed->setLook(look);
    }
}

Gap::Gap(double width, QWidget* parent) : QWidget(parent), m_width(width)
{
    setLook(startingLook());
}

Button::Button(Kind kind, const QString& name, QWidget* parent) : QPushButton(parent), m_kind(kind), m_look(startingLook())
{
    setObjectName(name);
    // A click leaves the focus where it is, mostly in the search field.
    setFocusPolicy(Qt::TabFocus);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setAttribute(Qt::WA_Hover);
    if (kind == Kind::Chip) // its label becomes bold, which needs more room
        connect(this, &QPushButton::toggled, this, &Button::updateGeometry);
}

void Button::setKey(const QString& key)
{
    m_key = key;
    updateGeometry();
    update();
}

void Button::setLabel(const QString& label)
{
    m_label = label;
    setText(QString(label).replace(u'&', QStringLiteral("&&"))); // for screen readers; no key is meant
    updateGeometry();
    update();
}

void Button::setWaiting(bool waiting)
{
    m_isWaiting = waiting;
    update();
}

void Button::setLook(const Look& look)
{
    m_look = look;
    updateGeometry();
    update();
}

QFont Button::labelFont() const
{
    const double size = m_kind == Kind::Chip ? 14 : 15;
    const bool strong = m_kind == Kind::Main || (m_kind == Kind::Chip && isChecked());
    return m_look.font(size, strong ? QFont::DemiBold : QFont::Normal);
}

QString Button::shownLabel() const
{
    // Names of programs can be of any length.
    return QFontMetrics(labelFont()).elidedText(m_label, Qt::ElideRight, m_look.px(260));
}

int Button::contentWidth() const
{
    const int gap = m_look.px(8);
    int width = 0;
    const auto add = [&](int part) { width += part + (width > 0 ? gap : 0); };
    if (m_symbol)
        add(m_look.px(m_kind == Kind::Chip ? 16 : 18));
    if (!m_label.isEmpty())
        add(QFontMetrics(labelFont()).horizontalAdvance(shownLabel()));
    if (!m_key.isEmpty())
        add(m_kind == Kind::Main ? QFontMetrics(m_look.font(15)).horizontalAdvance(m_key) : KeyCap::sizeOf(m_key, m_look).width());
    if (m_trailing)
        add(m_look.px(14));
    return width;
}

QSize Button::sizeHint() const
{
    const int textHeight = QFontMetrics(labelFont()).height() + m_look.px(8);
    switch (m_kind) {
    case Kind::Chip: return {contentWidth() + 2 * m_look.px(12), std::max(m_look.px(30), textHeight)};
    case Kind::IconOnly: return {m_look.px(30), m_look.px(30)};
    case Kind::Main:
    case Kind::Normal:
    case Kind::Warning:
    case Kind::Item: break;
    }
    return {std::max(contentWidth() + 2 * m_look.px(14), m_look.px(m_width)), std::max(m_look.px(m_kind == Kind::Item ? 40 : 36), textHeight)};
}

void Button::paintEvent(QPaintEvent*)
{
    const Colours& colours = m_look.colours();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    const bool isMain = m_kind == Kind::Main, isWarning = m_kind == Kind::Warning && isEnabled(), isItem = m_kind == Kind::Item;
    const bool isActive = isEnabled() && !m_isWaiting && (underMouse() || isDown());
    QColor back = isMain ? colours.acc : m_kind == Kind::Normal ? colours.field : colours.win;
    QColor border = isMain ? colours.acc : colours.line;
    if (!isMain && (isActive || isChecked()))
        back = colours.accbg;
    if (isChecked())
        border = colours.acc;
    if (isWarning) {
        back = colours.laterbg;
        border = colours.later;
    }
    if (isItem)
        border = back;
    if ((m_kind != Kind::IconOnly && !isItem) || isActive || isChecked()) {
        painter.setPen(QPen(border, 1));
        painter.setBrush(back);
        const double radius = m_kind == Kind::Chip ? height() / 2.0 - 0.5 : m_look.px(8);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
    }

    const QColor ink = isMain ? colours.onacc : isWarning ? colours.later : isEnabled() && !m_isWaiting ? colours.ink : colours.mute;
    const int gap = m_look.px(8);
    int left = m_width > 0 ? m_look.px(14) : (width() - contentWidth()) / 2;
    const auto drawIcon = [&](Icon symbol, int size) {
        app::icon(symbol, ink).paint(&painter, left, (height() - size) / 2, size, size);
        left += size + gap;
    };
    const auto drawText = [&](const QString& text, const QFont& font) {
        painter.setFont(font);
        painter.setPen(ink);
        const int width = QFontMetrics(font).horizontalAdvance(text);
        painter.drawText(QRect(left, 0, width + 1, height()), Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, text);
        left += width + gap;
    };
    if (m_symbol)
        drawIcon(*m_symbol, m_look.px(m_kind == Kind::Chip ? 16 : 18));
    if (!m_label.isEmpty())
        drawText(shownLabel(), labelFont());
    if (!m_key.isEmpty() && isMain) {
        drawText(m_key, m_look.font(15));
    } else if (!m_key.isEmpty()) {
        const QSize size = KeyCap::sizeOf(m_key, m_look);
        KeyCap::draw(painter, QRect(QPoint(left, (height() - size.height()) / 2), size), m_key, m_look);
        left += size.width() + gap;
    }
    if (m_trailing && m_width > 0)
        left = width() - m_look.px(14) - m_look.px(14);
    if (m_trailing)
        drawIcon(*m_trailing, m_look.px(14));
}

void Button::keyPressEvent(QKeyEvent* event)
{
    switch (event->key()) {
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (!m_isWaiting)
            click();
        break;
    case Qt::Key_Space:
        if (!m_isWaiting)
            QPushButton::keyPressEvent(event);
        break;
    case Qt::Key_Up: // Qt would move the focus; here these keys move the selection in the list
    case Qt::Key_Down:
        event->ignore();
        break;
    default:
        QPushButton::keyPressEvent(event);
    }
}

void Button::mousePressEvent(QMouseEvent* event)
{
    if (!m_isWaiting)
        QPushButton::mousePressEvent(event);
}

Switch::Switch(const QString& name, QWidget* parent) : QCheckBox(parent), m_look(startingLook())
{
    setObjectName(name);
    setFocusPolicy(Qt::TabFocus); // as the buttons
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setProperty(FocusRing::wanted, true);
}

void Switch::setLook(const Look& look)
{
    m_look = look;
    updateGeometry();
    update();
}

void Switch::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    if (!isEnabled())
        painter.setOpacity(0.5);
    painter.setBrush(isChecked() ? m_look.colours().acc : m_look.colours().mute);
    painter.drawRoundedRect(rect(), height() / 2.0, height() / 2.0);
    const int edge = m_look.px(3), knob = height() - 2 * edge;
    painter.setBrush(m_look.colours().win);
    painter.drawEllipse(isChecked() ? width() - edge - knob : edge, edge, knob, knob);
}

KeyCap::KeyCap(const QString& key, QWidget* parent) : QWidget(parent), m_key(key), m_look(startingLook())
{
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

void KeyCap::setLook(const Look& look)
{
    m_look = look;
    updateGeometry();
    update();
}

QSize KeyCap::sizeOf(const QString& key, const Look& look)
{
    const QFontMetrics metrics(look.font(12, QFont::DemiBold));
    const int height = metrics.height() + look.px(4);
    return {std::max(metrics.horizontalAdvance(key) + 2 * look.px(7), height), height};
}

QSize KeyCap::sizeHint() const
{
    return sizeOf(m_key, m_look);
}

void KeyCap::draw(QPainter& painter, const QRect& area, const QString& key, const Look& look)
{
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(look.colours().line, 1));
    painter.setBrush(look.colours().field);
    painter.drawRoundedRect(QRectF(area).adjusted(0.5, 0.5, -0.5, -0.5), look.px(5), look.px(5));
    painter.setPen(look.colours().ink);
    painter.setFont(look.font(12, QFont::DemiBold));
    painter.drawText(area, Qt::AlignCenter | Qt::TextSingleLine, key);
}

void KeyCap::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    draw(painter, rect(), m_key, m_look);
}

Label::Label(const QString& name, double size, QColor Colours::* colour, QFont::Weight weight, QWidget* parent)
    : QLabel(parent), m_size(size), m_colour(colour), m_weight(weight), m_look(startingLook())
{
    setObjectName(name);
    setTextFormat(Qt::PlainText);
}

void Label::setColour(QColor Colours::* colour)
{
    m_colour = colour;
    setLook(m_look);
}

void Label::setLook(const Look& look)
{
    m_look = look;
    setFont(look.font(m_size, m_weight));
    QPalette colours = palette();
    colours.setColor(QPalette::WindowText, look.colours().*m_colour);
    setPalette(colours);
}

void Label::setOneLine()
{
    m_isOneLine = true;
    QSizePolicy policy = sizePolicy();
    policy.setHorizontalPolicy(QSizePolicy::Ignored);
    setSizePolicy(policy);
}

void Label::paintEvent(QPaintEvent* event)
{
    const QString shown = m_isOneLine ? fontMetrics().elidedText(text(), Qt::ElideRight, width()) : text();
    if (m_isOneLine)
        setToolTip(shown == text() ? QString() : QStringLiteral("<qt>%1</qt>").arg(text().toHtmlEscaped()));
    if (shown == text()) {
        QLabel::paintEvent(event);
        return;
    }
    QPainter painter(this);
    painter.setPen(palette().color(QPalette::WindowText));
    painter.drawText(rect(), Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, shown);
}

bool Label::event(QEvent* event)
{
    const bool isHandled = QLabel::event(event);
    // Before a widget is shown for the first time, the style sheet puts back the palette that it had when the sheet
    // was set, so a theme that came later would be lost.
    if (event->type() == QEvent::Polish)
        setLook(m_look);
    return isHandled;
}

Symbol::Symbol(Icon symbol, QColor Colours::* colour, double size, QWidget* parent)
    : QWidget(parent), m_symbol(symbol), m_size(size), m_colour(colour), m_look(startingLook())
{
}

void Symbol::setLook(const Look& look)
{
    m_look = look;
    setFixedSize(look.px(m_size), look.px(m_size));
    update();
}

void Symbol::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    icon(m_symbol, m_look.colours().*m_colour).paint(&painter, rect());
}

Area::Area(QColor Colours::* colour, QWidget* parent) : QWidget(parent), m_colour(colour) {}

void Area::setLook(const Look& look)
{
    m_shown = look.colours().*m_colour;
    update();
}

void Area::paintEvent(QPaintEvent*)
{
    QPainter(this).fillRect(rect(), m_shown);
}

Panel::Panel(const Look& look, QWidget* parent) : QWidget(parent), m_look(look) {}

void Panel::setLook(const Look& look)
{
    m_look = look;
    update();
}

void Panel::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(m_look.colours().accbg);
    painter.drawRoundedRect(rect(), m_look.px(8), m_look.px(8));
}

FocusRing::FocusRing(QWidget* window) : QWidget(window), m_look(startingLook())
{
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setFocusPolicy(Qt::NoFocus);
    hide();
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget*, QWidget* now) { follow(now); });
}

void FocusRing::setLook(const Look& look)
{
    m_look = look;
    update();
}

void FocusRing::follow(QWidget* focused)
{
    if (m_focused) {
        for (QWidget* widget = m_focused; widget && widget != window(); widget = widget->parentWidget())
            widget->removeEventFilter(this);
    }
    m_focused = qobject_cast<Button*>(focused) || (focused && focused->property(wanted).toBool()) ? focused : nullptr;
    if (m_focused && m_focused->window() != window())
        m_focused = nullptr;
    // It also moves when something around it moves.
    for (QWidget* widget = m_focused; widget && widget != window(); widget = widget->parentWidget())
        widget->installEventFilter(this);
    place();
}

void FocusRing::place()
{
    const auto inWindow = [this](const QWidget* widget) { return QRect(widget->mapTo(window(), QPoint()), widget->size()); };
    QRect control, shown; // with the ring
    if (m_focused && m_focused->isVisible()) {
        control = inWindow(m_focused);
        shown = control.adjusted(-3, -3, 3, 3);
        // Not beside a scroll area out of which the control has been scrolled.
        for (const QWidget* inner = m_focused->parentWidget(); inner && inner != window(); inner = inner->parentWidget()) {
            const auto* area = qobject_cast<const QAbstractScrollArea*>(inner->parentWidget());
            if (!area || area->viewport() != inner)
                continue;
            const QRect open = inWindow(inner);
            shown = open.intersects(control) ? shown & open.adjusted(-3, -3, 3, 3) : QRect();
        }
    }
    setVisible(!shown.isEmpty());
    if (shown.isEmpty())
        return;
    const QRect ring = control.adjusted(-3, -3, 3, 3);
    setGeometry(ring);
    if (shown == ring)
        clearMask();
    else
        setMask(shown.translated(-ring.topLeft()));
    raise();
}

bool FocusRing::eventFilter(QObject* watched, QEvent* event)
{
    switch (event->type()) {
    case QEvent::Move:
    case QEvent::Resize:
    case QEvent::Show:
    case QEvent::Hide:
        QMetaObject::invokeMethod(this, &FocusRing::place, Qt::QueuedConnection);
        break;
    default:
        break;
    }
    return QWidget::eventFilter(watched, event);
}

void FocusRing::paintEvent(QPaintEvent*)
{
    if (!m_focused)
        return;
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(m_look.colours().acc, 2));
    // Round where the control is round.
    const auto* button = qobject_cast<Button*>(m_focused.data());
    const bool isRound = (button && button->isRound()) || qobject_cast<Switch*>(m_focused.data());
    const double radius = isRound ? height() / 2.0 - 1 : m_look.px(8) + 2;
    painter.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), radius, radius);
}

FieldFrame::FieldFrame(QWidget* parent) : QWidget(parent), m_look(startingLook()) {}

void FieldFrame::setField(QWidget* field)
{
    m_field = field;
    setFocusProxy(field);
    field->installEventFilter(this);
}

void FieldFrame::setLook(const Look& look)
{
    m_look = look;
    if (auto* line = qobject_cast<QLineEdit*>(m_field)) // that of the window does not reach it
        line->setFont(look.font(15));
    update();
}

bool FieldFrame::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut)
        update();
    return QWidget::eventFilter(watched, event);
}

void FieldFrame::paintEvent(QPaintEvent*)
{
    const bool active = m_field && m_field->hasFocus();
    const double width = active ? 2 : 1;
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(active ? m_look.colours().acc : m_look.colours().line, width));
    painter.setBrush(m_look.colours().field);
    const double inset = width / 2;
    painter.drawRoundedRect(QRectF(rect()).adjusted(inset, inset, -inset, -inset), m_look.px(8), m_look.px(8));
}

} // namespace clip::app
