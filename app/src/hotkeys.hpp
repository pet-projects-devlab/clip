#pragma once

#include "wording.hpp"

#include <QKeySequence>
#include <QMap>
#include <QObject>
#include <QQueue>

#include <functional>
#include <memory>
#include <optional>

namespace clip::app {

class GnomeDesktop;
class Settings;

// What can be called from any program by a key combination, in the order of the settings page.
enum class Function {
    Quick,
    History,
    Plain, // paste without formatting; this one and the next have no combination until the user sets one
    Pause  // or go on recording
};

QKeySequence defaultHotkey(Function function); // empty if it has none

struct HotkeyState {
    QKeySequence works = {}; // empty: none
    bool isTaken = false;    // `wanted` belongs to another program
    // Its name, if the desktop tells it. If `wanted` works all the same, that program has it as well.
    QString owner = {};
    QKeySequence wanted = {}; // what the function should have
    QString ownerFunction = {};
    std::optional<Function> holder = {}; // the one that has `wanted` if it is Clip itself
    bool operator==(const HotkeyState&) const = default;
};

// Why a function did not get a combination: it is taken, or else the desktop did not give it.
struct Refused {
    bool isTaken = false;
    QString owner = {}, ownerFunction = {};
    std::optional<Function> holder = {};
    bool operator==(const Refused&) const = default;
};
using Refusals = QMap<Function, Refused>;
using Combinations = QMap<Function, QKeySequence>; // an empty one: none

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
    // session of GNOME on Wayland. The settings keep the combinations where the desktop does not.
    static std::unique_ptr<Hotkeys> forDesktop(const Wording& wording, GnomeDesktop* gnome, Settings& settings);

    virtual Kind kind() const = 0;
    virtual HotkeyState state(Function function) const = 0;
    virtual QList<Function> functions() const { return {Function::Quick, Function::History, Function::Plain, Function::Pause}; }
    virtual bool canBeSet() const { return kind() != Kind::None; } // now; changed() tells when that changes
    // The user looks at them now: what the desktop has not answered yet is asked for again.
    virtual void askAgain() {}
    // While the user enters one, on GNOME: there nothing else keeps Clip's own from acting.
    virtual void rest(bool) {}

    // Gives these functions other combinations. A refused one keeps what it has. The answer comes after changed(), at once
    // or later; a further change waits for it.
    using Answered = std::function<void(const Refusals&)>;
    void change(const Combinations& wanted, Answered answered);

    // The user has read that a combination is taken, and is not told again before Clip starts anew.
    void dismissReport() { m_isReportDismissed = true; }
    bool isReportDismissed() const { return m_isReportDismissed; }

signals:
    void pressed(clip::app::Function function); // once, however long it is held
    void changed();

protected:
    // Tries to give all functions these combinations, brings state() in line and answers with those that did not get theirs.
    // Touches only what differs. No two are the same, unless they have been so before. Without a way to do it, all are refused.
    virtual void apply(const Combinations& whole, Answered answered);
    // What the user has got, where the desktop does not keep it.
    virtual void keep(const Combinations&) {}

private:
    struct Change {
        Combinations wanted;
        Answered answered;
        Combinations before = {};
        Refusals refused = {};
    };
    void beginNextChange();
    void tryChange();

    QQueue<Change> m_changes; // the first one is being made
    bool m_isChanging = false;
    bool m_isReportDismissed = false;
};

// For the message about taken combinations and for the menu.
QString takenText(const Hotkeys& hotkeys, const Wording& wording); // empty if none is taken
QString menuText(const Hotkeys& hotkeys, Function function, const Wording& wording);
QString readyText(const Hotkeys& hotkeys, const Wording& wording); // after the extension was turned on; empty if none works
QString helpText(Function function, const Wording& wording); // how to set one by hand

// A program in Plasma that has a combination.
struct HotkeyOwner {
    QString component, name, function;
};
using OwnersOf = std::function<QList<HotkeyOwner>(const QKeySequence&)>;
QList<HotkeyOwner> ownersInPlasma(const QKeySequence& keys); // up to Plasma 6.3 one at most

std::unique_ptr<Hotkeys> makePlasmaHotkeys(const Wording& wording, OwnersOf owners = ownersInPlasma);
std::unique_ptr<Hotkeys> makeX11Hotkeys(Settings& settings);
std::unique_ptr<Hotkeys> makeGnomeHotkeys(GnomeDesktop& desktop, Settings& settings, int againMs = 1'000);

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
