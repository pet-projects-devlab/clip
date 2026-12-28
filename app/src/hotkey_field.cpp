#include "hotkey_field.hpp"

#include <QApplication>
#include <QKeyEvent>
#include <QPainter>
#include <QRegularExpression>

#include <xcb/xcb.h>

#include <algorithm>
#include <cstdlib>
#include <utility>

namespace clip::app {

namespace {

// Because Shift changes the meaning of a key.
quint32 placeOf(const QKeyEvent& event)
{
    return event.nativeScanCode() != 0 ? event.nativeScanCode() : static_cast<quint32>(event.key()) | 0x8000'0000U;
}

// X11 repeats a held key as pairs of release and press, and a slow program can see the release alone.
bool isStillDown(quint32 place)
{
    const auto* x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
    if (!x11 || place > 255)
        return false;
    xcb_connection_t* connection = x11->connection();
    const std::unique_ptr<xcb_query_keymap_reply_t, decltype(&std::free)> keys(
        xcb_query_keymap_reply(connection, xcb_query_keymap(connection), nullptr), &std::free);
    return keys && (keys->keys[place / 8] >> (place % 8) & 1) != 0;
}

// The key as the modifier it is, or as it was called. With Shift the keymap calls Alt Meta, and where two modifiers switch the
// layout, the second one has no name that Qt knows.
int modifierKey(const QKeyEvent& event)
{
    const quint32 place = event.nativeScanCode();
    const bool isAltPlace = place == 64 || place == 108;
    switch (event.key()) {
    case Qt::Key_Control:
    case Qt::Key_Shift:
    case Qt::Key_Alt:
    case Qt::Key_AltGr: return event.key();
    case Qt::Key_Meta:
    case Qt::Key_Super_L:
    case Qt::Key_Super_R: return isAltPlace ? Qt::Key_Alt : Qt::Key_Meta;
    case 0:
    case Qt::Key_unknown: break;
    default: return event.key();
    }
    switch (place) {
    case 37:
    case 105: return Qt::Key_Control;
    case 50:
    case 62: return Qt::Key_Shift;
    case 64: return Qt::Key_Alt;
    default: return event.key();
    }
}

Qt::KeyboardModifier modifierOf(int key)
{
    switch (key) {
    case Qt::Key_Control: return Qt::ControlModifier;
    case Qt::Key_Shift: return Qt::ShiftModifier;
    case Qt::Key_Alt: return Qt::AltModifier;
    case Qt::Key_Meta: return Qt::MetaModifier;
    case Qt::Key_AltGr: return Qt::GroupSwitchModifier;
    default: return Qt::NoModifier;
    }
}

const Look& startingLook()
{
    static const Look look(false, QApplication::font());
    return look;
}

} // namespace

HotkeyField::HotkeyField(const QString& name, const Wording& wording, Hold hold, QWidget* parent)
    : QPushButton(parent), m_wording(wording), m_makeHold(std::move(hold)), m_look(startingLook())
{
    setObjectName(name);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setAttribute(Qt::WA_Hover);
    setProperty(FocusRing::wanted, true);
    setAutoDefault(false); // else Enter in a dialog would click it from anywhere
    connect(this, &QPushButton::clicked, this, &HotkeyField::begin);
    refresh();
}

HotkeyField::~HotkeyField() = default;

void HotkeyField::setPurpose(const QString& purpose)
{
    m_purpose = purpose;
    refresh();
}

void HotkeyField::setKeys(const QKeySequence& keys)
{
    m_keys = keys;
    refresh();
}

void HotkeyField::setLook(const Look& look)
{
    m_look = look;
    updateGeometry();
    update();
}

void HotkeyField::begin()
{
    if (m_state != State::Idle)
        return;
    setFocus(Qt::OtherFocusReason);
    m_state = State::Entering;
    if (!std::exchange(m_isListening, true))
        qApp->installEventFilter(this);
    if (!m_hold && m_makeHold)
        m_hold = m_makeHold(this);
    refresh();
}

void HotkeyField::answer(bool isDone)
{
    if (m_state != State::Waiting)
        return;
    if (isDone) {
        end();
        return;
    }
    m_state = State::Entering;
    refresh();
}

void HotkeyField::end()
{
    if (m_state == State::Idle)
        return;
    m_state = State::Idle;
    setAccessibleDescription({});
    refresh();
    letGoIfDone();
    emit ended();
}

// Not earlier than all keys are up: the repeat of a held one would open a window at once.
void HotkeyField::letGoIfDone()
{
    if (m_state != State::Idle || !m_down.empty() || !m_isListening)
        return;
    m_isListening = false;
    qApp->removeEventFilter(this);
    m_hold.reset();
}

void HotkeyField::forgetKeys()
{
    m_down.clear();
    letGoIfDone();
}

bool HotkeyField::event(QEvent* event)
{
    switch (event->type()) {
    case QEvent::ShortcutOverride:
        if (m_isListening) {
            event->accept();
            return true;
        }
        break;
    case QEvent::WindowDeactivate: // from now on nobody tells which keys go up
    case QEvent::Hide:
        end();
        forgetKeys();
        break;
    default: break;
    }
    return QPushButton::event(event);
}

bool HotkeyField::eventFilter(QObject* watched, QEvent* event)
{
    if (watched->isWidgetType()) {
        if (event->type() == QEvent::KeyRelease)
            release(*static_cast<QKeyEvent*>(event)); // also if another field has the keyboard by now
        else if (event->type() == QEvent::MouseButtonPress && watched != this)
            end();
    }
    return QPushButton::eventFilter(watched, event);
}

bool HotkeyField::focusNextPrevChild(bool next)
{
    return !m_isListening && QPushButton::focusNextPrevChild(next);
}

void HotkeyField::focusOutEvent(QFocusEvent* event)
{
    end();
    QPushButton::focusOutEvent(event);
}

void HotkeyField::keyPressEvent(QKeyEvent* event)
{
    // A held key that began or ended the entering, or was chosen, means nothing more, neither here nor for the window.
    if (event->isAutoRepeat() || m_down.contains(placeOf(*event))) {
        event->setAccepted(m_isListening);
        return;
    }
    if (m_isListening)
        m_down[placeOf(*event)] = modifierKey(*event);
    if (m_state != State::Idle) {
        enter(*event);
        event->accept();
        return;
    }
    const int key = event->key();
    if (key == Qt::Key_Space || key == Qt::Key_Return || key == Qt::Key_Enter) {
        begin();
        m_down[placeOf(*event)] = key;
        event->accept();
    } else {
        event->ignore();
    }
}

void HotkeyField::keyReleaseEvent(QKeyEvent* event)
{
    event->accept(); // the filter has seen it
}

void HotkeyField::release(const QKeyEvent& event)
{
    if (event.isAutoRepeat() || !m_down.contains(placeOf(event)) || isStillDown(placeOf(event)))
        return;
    m_down.erase(placeOf(event));
    refresh();
    letGoIfDone();
}

void HotkeyField::enter(const QKeyEvent& event)
{
    if (m_state == State::Waiting)
        return;
    if (modifierOf(modifierKey(event)) != Qt::NoModifier) {
        refresh();
        return;
    }
    const Qt::KeyboardModifiers held = event.modifiers() | (heldModifiers() & Qt::GroupSwitchModifier);
    if ((held & ~Qt::KeypadModifier) == Qt::NoModifier) {
        if (event.key() == Qt::Key_Escape || event.key() == Qt::Key_Tab) {
            end();
            return;
        }
        if (event.key() == Qt::Key_Backspace) {
            m_tried = {};
            m_state = State::Waiting;
            setAccessibleDescription({});
            refresh();
            emit chosen({});
            return;
        }
    }
    const Stroke stroke{held, event.key(), event.nativeScanCode()};
    const auto answer = hotkeyOf(stroke);
    if (const auto* refusal = std::get_if<Refusal>(&answer)) {
        const QString keys = hotkeyText(meantBy(stroke));
        setAccessibleDescription(refusalText(*refusal, keys, m_wording));
        emit refused(*refusal, keys);
        return;
    }
    m_tried = std::get<QKeySequence>(answer);
    m_state = State::Waiting;
    setAccessibleDescription({});
    refresh();
    emit chosen(m_tried);
}

Qt::KeyboardModifiers HotkeyField::heldModifiers() const
{
    Qt::KeyboardModifiers held;
    for (const auto& [place, key] : m_down)
        held |= modifierOf(key);
    return held;
}

// The text says what is drawn.
void HotkeyField::refresh()
{
    const QKeySequence keys = m_state == State::Waiting ? m_tried : m_keys;
    QString shown = keys.isEmpty() ? m_wording(text::hotkeyNotSet) : hotkeyText(keys);
    if (m_state == State::Entering) {
        const Qt::KeyboardModifiers held = heldModifiers();
        shown.clear();
        for (const auto& [modifier, name] : {std::pair(Qt::MetaModifier, "Win+"), {Qt::ControlModifier, "Ctrl+"}, {Qt::AltModifier, "Alt+"},
                                             {Qt::ShiftModifier, "Shift+"}}) {
            if (held & modifier)
                shown += QLatin1String(name);
        }
        shown = shown.isEmpty() ? m_wording(text::hotkeyPress) : shown + QChar(u'…');
    }
    setText(shown);
    // Not each key that goes down: that would be read aloud every time.
    const QString spoken = m_state == State::Entering ? m_wording(text::hotkeyPress) : shown;
    const QString name = m_purpose.isEmpty() ? spoken : m_purpose + QStringLiteral(": ") + spoken;
    if (name != accessibleName())
        setAccessibleName(name);
    updateGeometry();
    update();
}

// Each key by itself, or nothing if the text is a sentence.
QStringList HotkeyField::shownKeys() const
{
    const bool isSentence = m_state == State::Entering ? !heldModifiers().toInt() || heldModifiers() == Qt::GroupSwitchModifier
                                                       : (m_state == State::Waiting ? m_tried : m_keys).isEmpty();
    // The plus sign can be a key itself.
    static const QRegularExpression between(QStringLiteral("(?<=[^+])\\+(?=.)"));
    return isSentence ? QStringList() : text().split(between);
}

int HotkeyField::contentWidth() const
{
    const QStringList keys = shownKeys();
    if (keys.isEmpty())
        return QFontMetrics(m_look.font(15)).horizontalAdvance(text());
    int width = m_look.px(4) * static_cast<int>(keys.size() - 1);
    for (const QString& key : keys)
        width += KeyCap::sizeOf(key, m_look).width();
    return width;
}

QSize HotkeyField::sizeHint() const
{
    const int textHeight = QFontMetrics(m_look.font(15)).height() + m_look.px(8);
    return {std::max(contentWidth() + 2 * m_look.px(14), m_look.px(210)), std::max(m_look.px(36), textHeight)};
}

void HotkeyField::paintEvent(QPaintEvent*)
{
    const Colours& colours = m_look.colours();
    const bool isEntering = m_state != State::Idle;
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(isEntering ? colours.acc : colours.line, isEntering ? 2 : 1));
    painter.setBrush(isEntering || underMouse() ? colours.accbg : colours.field);
    const double inset = isEntering ? 1 : 0.5;
    painter.drawRoundedRect(QRectF(rect()).adjusted(inset, inset, -inset, -inset), m_look.px(8), m_look.px(8));

    const QStringList keys = shownKeys();
    if (keys.isEmpty()) {
        painter.setPen(m_state == State::Entering ? colours.mute : colours.ink);
        painter.setFont(m_look.font(15));
        painter.drawText(rect(), Qt::AlignCenter | Qt::TextSingleLine, text());
        return;
    }
    int left = (width() - contentWidth()) / 2;
    for (const QString& key : keys) {
        const QSize size = KeyCap::sizeOf(key, m_look);
        KeyCap::draw(painter, QRect(QPoint(left, (height() - size.height()) / 2), size), key, m_look);
        left += size.width() + m_look.px(4);
    }
}

} // namespace clip::app
