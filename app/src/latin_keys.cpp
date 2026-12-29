#include "latin_keys.hpp"
#include "held_keys.hpp"
#include "hotkey_field.hpp"
#include "hotkey_rules.hpp"

#include <QApplication>
#include <QInputMethodEvent>
#include <QKeyEvent>

namespace clip::app {

namespace {

bool isOtherLetter(int key)
{
    const auto letter = static_cast<char32_t>(key);
    return key > 0 && key < Qt::Key_Escape && QChar::isLetter(letter) && QChar::script(letter) != QChar::Script_Latin;
}

bool isWithCtrl(const QKeyEvent& key)
{
    const Qt::KeyboardModifiers held = key.modifiers() & ~Qt::KeypadModifier;
    return held == Qt::ControlModifier || held == (Qt::ControlModifier | Qt::ShiftModifier);
}

} // namespace

LatinKeys::LatinKeys(QObject* parent) : QObject(parent) { qApp->installEventFilter(this); }

void LatinKeys::noteComposition(QObject* field, const QEvent& event)
{
    if (event.type() == QEvent::InputMethod)
        m_composing = static_cast<const QInputMethodEvent&>(event).preeditString().isEmpty() ? nullptr : field;
    else if (event.type() == QEvent::FocusOut && field == m_composing)
        m_composing = nullptr;
}

bool LatinKeys::eventFilter(QObject* watched, QEvent* event)
{
    noteComposition(watched, *event);
    // Each key comes to the window first, once, and then to its widgets.
    if ((event->type() != QEvent::KeyPress && event->type() != QEvent::KeyRelease) || !watched->isWindowType())
        return false;
    const auto& key = *static_cast<QKeyEvent*>(event);
    const quint32 place = placeOf(key);
    int meant = key.key();
    if (event->type() == QEvent::KeyPress) {
        if (!m_composing && isWithCtrl(key) && isOtherLetter(key.key()) && !qobject_cast<HotkeyField*>(QApplication::focusWidget()))
            meant = meantBy({Qt::NoModifier, key.key(), key.nativeScanCode()})[0].key();
        if (meant != key.key())
            m_changed[place] = meant;
        else if (const auto changed = m_changed.find(place); changed != m_changed.end() && changed->second != meant)
            m_changed.erase(changed); // it is pressed as another key now; the same one is what this filter has sent
    } else if (const auto changed = m_changed.find(place); changed != m_changed.end()) {
        meant = changed->second;
        if (!key.isAutoRepeat() && meant != key.key())
            m_changed.erase(changed);
    }
    if (meant == key.key())
        return false;
    QKeyEvent copy(event->type(), meant, key.modifiers(), key.nativeScanCode(), key.nativeVirtualKey(), key.nativeModifiers(), key.text(),
                   key.isAutoRepeat(), static_cast<quint16>(key.count()), key.device());
    copy.setTimestamp(key.timestamp());
    QCoreApplication::sendEvent(watched, &copy);
    event->setAccepted(copy.isAccepted());
    return true;
}

} // namespace clip::app
