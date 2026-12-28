#pragma once

#include <QObject>

#include <set>

class QKeyEvent;

namespace clip::app {

// On X11 a key that repeats is released and pressed again, and a slow program can see the release alone. The X server
// knows whether it is still down. Elsewhere the answer is no.
bool isKeyDownOnX11(quint32 scanCode);
// The place of a key, because Shift changes its meaning.
quint32 placeOf(const QKeyEvent& key);

// The keys that have been pressed in a window of Clip and not released yet. Forgets them when Clip loses the keyboard,
// because then it does not hear of the release.
class HeldKeys : public QObject {
    Q_OBJECT
public:
    explicit HeldKeys(QObject* parent = nullptr);
    bool isEmpty() const { return m_held.empty(); }
    void forget(); // as if all had been released

signals:
    void released(); // all of them

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    std::set<quint32> m_held;
};

} // namespace clip::app
