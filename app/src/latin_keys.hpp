#pragma once

#include <QObject>
#include <QPointer>

#include <map>

namespace clip::app {

// Ctrl keys for layouts without Latin letters, in all windows and in Qt's own fields: with Ctrl, or Ctrl and Shift, a letter that is
// not Latin becomes what its place has on the English keyboard. Installs itself on the application; what has been installed
// before sees only the new key.
class LatinKeys : public QObject {
    Q_OBJECT
public:
    explicit LatinKeys(QObject* parent = nullptr);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void noteComposition(QObject* field, const QEvent& event);

    QPointer<QObject> m_composing; // the field in which an input method composes text now: its keys are left alone
    std::map<quint32, int> m_changed; // the keys that are down, by their places: a release is the same key as its press
};

} // namespace clip::app
