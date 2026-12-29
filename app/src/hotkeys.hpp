#pragma once

#include "wording.hpp"

#include <QKeySequence>
#include <QObject>

#include <memory>

namespace clip::app {

class GnomeDesktop;

// What can be called from any program by a key combination.
enum class Function {
    Quick,
    History,
    Plain // paste without formatting; has no combination until the user sets one
};

QKeySequence defaultHotkey(Function function); // empty if it has none

struct HotkeyState {
    QKeySequence works; // empty: none
    bool isTaken = false; // the default belongs to another program
    QString owner;        // its name, if the desktop tells it
    bool operator==(const HotkeyState&) const = default;
};

// The key combinations that work in every program. A combination that another program has is never taken away from it.
class Hotkeys : public QObject {
    Q_OBJECT
public:
    enum class Kind {
        Plasma, // the user sees and changes them in the system settings
        X11,
        Gnome, // held by the extension
        None // the desktop gives a program no way to have some
    };

    // Those of this session. The start does not wait for the desktop: what works comes with changed(). `gnome`: in a
    // session of GNOME on Wayland.
    static std::unique_ptr<Hotkeys> forDesktop(const Wording& wording, GnomeDesktop* gnome);

    virtual Kind kind() const = 0;
    virtual HotkeyState state(Function function) const = 0;
    // The user looks at them now: what the desktop has not answered yet is asked for again.
    virtual void askAgain() {}

    // The user has read that a combination is taken, and is not told again before Clip starts anew.
    void dismissReport() { m_isReportDismissed = true; }
    bool isReportDismissed() const { return m_isReportDismissed; }

signals:
    void pressed(clip::app::Function function); // once, however long it is held
    void changed();

private:
    bool m_isReportDismissed = false;
};

// For the message about taken combinations and for the menu.
QString takenText(const Hotkeys& hotkeys, const Wording& wording); // empty if none is taken
QString menuText(const Hotkeys& hotkeys, Function function, const Wording& wording);
QString readyText(const Hotkeys& hotkeys, const Wording& wording); // after the extension was turned on; empty if none works
QString helpText(Function function, const Wording& wording); // how to set one by hand

std::unique_ptr<Hotkeys> makePlasmaHotkeys(const Wording& wording);
std::unique_ptr<Hotkeys> makeX11Hotkeys();
std::unique_ptr<Hotkeys> makeGnomeHotkeys(GnomeDesktop& desktop, int againMs = 1'000);

// What Clip remembers of a combination on Plasma, because an empty one there may be taken or removed by the user.
enum class HotkeyNote { Never, Works, Taken };

// Whether to ask Plasma for the default. Plasma 6.8 would give it although another program has it.
bool mayAskForHotkey(HotkeyNote note, bool hasOtherOwner);

enum class HotkeyMeaning {
    Works,
    Taken,
    Free,   // nobody has the default, but Clip has not got it yet
    Removed // by the user, who does not want to hear about it
};
HotkeyMeaning meaningOf(HotkeyNote note, const QKeySequence& given, const QKeySequence& wanted, bool hasOtherOwner);

} // namespace clip::app
