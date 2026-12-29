#pragma once

#include "process.hpp"

#include <QByteArray>
#include <QDeadlineTimer>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QTimer>

#include <functional>
#include <optional>

namespace clip::app {

enum class PasteKeys { CtrlV, CtrlShiftV, CtrlShiftInsert };

// A window of another program. Its title is never asked for.
struct Target {
    QByteArray window; // how the desktop names it
    QString program;   // the id of its desktop entry
    QString windowClass;
    QString name; // for the user
    qint64 pid = 0;
    PasteKeys keys = PasteKeys::CtrlV;
    bool canPaste = true; // else it has no keys that Clip could press
};

enum class PasteKey { Ctrl, Shift, V, Insert }; // places on the keyboard, whatever the layout is
inline size_t qHash(PasteKey key, size_t seed = 0) { return ::qHash(static_cast<int>(key), seed); }

// What the desktop has done with the keys.
struct Sent {
    enum class Result {
        Done,          // V has been pressed; whether the target has seen it is another question
        NotSent,       // V has not been pressed
        ClipboardLost, // the same, because somebody else has copied
        KeyTaken,      // the same, because the combination belongs to the desktop
        Unsure         // V has been pressed, and nobody knows which window got it
    };
    Result result = Result::NotSent;
    qint64 pressedAt = 0; // of V or Insert, by monotonicNow()
};

struct Check {
    bool isTargetActive = false;
    bool ownsClipboard = false; // Clip does
    bool isUserKeyDown = false; // Clip's own keys do not count
};

struct PasteTimings {
    int gapMs = handover::timeFor("paste-gap", 20); // from one key event to the next
    int settleMs = handover::timeFor("paste-settle", 30);                              // between the two checks
    int limitMs = handover::timeFor("paste-limit", 1'000); // of each step
    int againMs = 50;                               // until something is asked again
    int choiceMs = 3'000;                           // from the choice; no keys later than that
    int ownKeysMs = handover::timeFor("paste-own-keys", 500); // from the keys, until a call cannot come from them any more
    int lateMs = handover::timeFor("paste-late", 10'000); // from the keys, until a request means nothing any more
};

qint64 monotonicNow(); // in microseconds

// What pasting needs from the desktop.
class PasteDesktop : public QObject {
    Q_OBJECT
public:
    enum class Access {
        Pending, // the desktop has not answered yet
        Ready,
        Refused, // it could, but does not let Clip
        None     // this kind of desktop offers nothing
    };
    virtual Access access() const = 0;
    virtual std::optional<Target> active() const = 0;   // now, if it is an ordinary window
    // The same after everything that the desktop had to say before; what is known may be older than the call of a hotkey.
    // None if the desktop does not answer.
    virtual void askActive(std::function<void(std::optional<Target>)> answer) { answer(active()); }
    virtual std::optional<Target> lastUsed() const = 0; // the last ordinary window before Clip's own
    virtual void activate(const Target& target) = 0;
    // Whether no key is down. The answer comes after everything that the desktop had to say before.
    virtual void askReleased(std::function<void(bool)> answer) = 0;
    // Whether these keys belong to the desktop, which would then take them.
    virtual void askTaken(PasteKeys, std::function<void(bool)> answer) { answer(false); }
    // Makes certain that the target has the keyboard and Clip the clipboard, presses the keys and releases them. It
    // begins no later than `end`. Then it says once what has become of it.
    virtual void send(const Target& target, PasteKeys keys, QDeadlineTimer end, std::function<void(Sent)> done) = 0;
    // Whether another window or none has had the keyboard since the target got it for this.
    virtual bool hasLeftTarget() const { return false; }
    // Clip is about to hand over so much that the keys would stay down for long: ends the sending before it returns.
    virtual void releaseEarly() {}
    // Those of a Clip that has crashed, where the desktop does not do it by itself.
    virtual void releaseLeftKeys() {}
    // The installed programs have been read, so windows can be told apart from now on.
    virtual void programsKnown() {}
    // Releases what is down. `done` is not called any more.
    virtual void cancel() = 0;

signals:
    void changed(); // windows, keys or access
};

// Where Clip can only copy.
class NoPasteDesktop : public PasteDesktop {
    Q_OBJECT
public:
    Access access() const override { return Access::None; }
    std::optional<Target> active() const override { return std::nullopt; }
    std::optional<Target> lastUsed() const override { return std::nullopt; }
    void activate(const Target&) override {}
    void askReleased(std::function<void(bool)> answer) override { answer(false); }
    void send(const Target&, PasteKeys, QDeadlineTimer, std::function<void(Sent)> done) override { done({}); }
    void cancel() override {}
};

// Where Clip checks and presses by itself: KWin and X11.
class KeyPasteDesktop : public PasteDesktop {
    Q_OBJECT
public:
    explicit KeyPasteDesktop(const PasteTimings& timings = {});

    void send(const Target& target, PasteKeys keys, QDeadlineTimer end, std::function<void(Sent)> done) override;
    void releaseEarly() override;
    void cancel() override; // a subclass calls it in its destructor, while it can still release

protected:
    // Whether the entry that was on the clipboard when the sending began is still there.
    bool ownsClipboard() const;
    // The desktop itself is asked, not what is known of it. `own` are the keys that Clip holds down.
    virtual void check(const Target& target, const QSet<PasteKey>& own, std::function<void(Check)> answer) = 0;
    virtual void press(PasteKey key) = 0; // returns when it is on its way
    virtual void release(PasteKey key) = 0;

private:
    enum class Step { Idle, Active, Settling, Keys };

    void ask();
    void checked(const Check& check);
    void pressNext();
    void releaseNext();
    void releaseAll();
    void lookAtTarget();
    void finish(Sent::Result result);

    const PasteTimings m_timings;
    Step m_step = Step::Idle;
    quint64 m_run = 0; // what belongs to an earlier one means nothing
    bool m_isAsking = false;
    bool m_hasSettled = false; // once at least
    Target m_target;
    QPointer<const QObject> m_entry; // on the clipboard
    QDeadlineTimer m_end;
    std::function<void(Sent)> m_done;
    QList<PasteKey> m_toPress;
    QList<PasteKey> m_down; // in the order in which they were pressed
    qint64 m_pressedAt = 0;
    QTimer m_limit;
    QTimer m_again;
    QTimer m_next; // the next key event, or the check after the pause
};

} // namespace clip::app
