#pragma once

#include "controls.hpp"
#include "hotkey_rules.hpp"
#include "hotkeys.hpp"
#include "settings.hpp"

#include <map>
#include <variant>

class QBoxLayout;

namespace clip::app {

class HotkeyField;

// What the page says until the settings window is closed. The page itself may be destroyed and built anew before that.
struct HotkeysPageState {
    struct Attempt {
        QString keys; // as hotkeyText() writes them
        std::variant<Refusal, Refused> reason;
        QKeySequence present; // what the function had then
    };
    QMap<Function, Attempt> failed; // the last one of a function, until it is tried again
};

// The combinations that work in every program, each with a field to enter another one.
class HotkeysPage : public QWidget, public Themed {
    Q_OBJECT
public:
    HotkeysPage(HotkeysPageState& state, Hotkeys& hotkeys, const Settings& settings, const Wording& wording, const Look& look);

    void setLook(const Look& look) override { m_look = look; }

protected:
    void showEvent(QShowEvent* event) override;

private:
    struct Row {
        QWidget* whole;
        Button* toDefault;
        HotkeyField* field;
        Label* reason;
        int attempts = 0;
    };

    void addHeading(const Text& words, double size, QFont::Weight weight, QColor Colours::* colour);
    Label* addLine(const char* name, QColor Colours::* colour);
    void addRow(Function function);
    void addBox();
    void addKeysInWindow();
    Label* addKey(const char* name, const QString& key); // what it does, to be said by show()
    void change(const Combinations& wanted);
    void show(); // the state as it is now
    void forgetOldAttempts();
    QString reasonFor(Function function, const HotkeyState& state) const;

    HotkeysPageState& m_state;
    Hotkeys& m_hotkeys;
    const Settings& m_settings;
    const Wording m_wording;
    Look m_look;
    QBoxLayout* m_rows;
    Label* m_notSaved;
    Label* m_impossible;
    std::map<Function, Row> m_functions;
    Button* m_allToDefault;
    Label* m_plain;
    QWidget* m_box = nullptr;
    Label* m_enter;
    Label* m_shiftEnter;
};

} // namespace clip::app
