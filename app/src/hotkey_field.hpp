#pragma once

#include "controls.hpp"
#include "hotkey_rules.hpp"
#include "shortcut_hold.hpp"

#include <QTimer>

#include <functional>
#include <map>
#include <memory>

namespace clip::app {

// Shows a combination and takes another one that the user presses. It only tells what was entered: whoever sets it says with
// answer() whether that has worked.
class HotkeyField : public QPushButton, public Themed {
    Q_OBJECT
public:
    // Called when entering begins; may give nothing.
    using Hold = std::function<std::unique_ptr<ShortcutHold>(QWidget*)>;

    HotkeyField(const QString& name, const Wording& wording, Hold hold, QWidget* parent = nullptr);
    ~HotkeyField() override;

    void setPurpose(const QString& purpose); // what the combination does, for reading aloud
    void setKeys(const QKeySequence& keys);  // shown while nothing is entered
    void answer(bool isDone);                // to chosen(); false: go on waiting for another one. Ignored if none is awaited

    void setLook(const Look& look) override;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

signals:
    void refused(clip::app::Refusal refusal, const QString& keys); // `keys` for refusalText()
    void chosen(const QKeySequence& keys);                         // empty: none is wanted
    void ended();                                                  // entering, for whatever reason

protected:
    bool event(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    bool focusNextPrevChild(bool next) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void paintEvent(QPaintEvent*) override;

private:
    enum class State { Idle, Entering, Waiting }; // Waiting: for the answer

    void begin();
    void end();
    void enter(const QKeyEvent& event);
    void release(const QKeyEvent& event);
    void letGoIfDone();
    void forgetKeys();
    Qt::KeyboardModifiers heldModifiers() const;
    Qt::KeyboardModifiers shownModifiers() const;
    void refresh();
    QStringList shownKeys() const;
    int contentWidth() const;

    const Wording m_wording;
    const Hold m_makeHold;
    QString m_purpose;
    QKeySequence m_keys;
    QKeySequence m_tried;
    State m_state = State::Idle;
    bool m_isListening = false;       // from the beginning until all keys are up again
    std::map<quint32, int> m_down;    // the keys seen going down since then, by their places
    QTimer m_untold;                  // looks for modifiers that no event tells of
    Qt::KeyboardModifiers m_shown;
    std::unique_ptr<ShortcutHold> m_hold;
    Look m_look;
};

} // namespace clip::app
