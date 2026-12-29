#pragma once

#include "paste_desktop.hpp"
#include "wording.hpp"

#include "clip/history_store.hpp"

#include <QPointer>

#include <atomic>

namespace clip::app {

enum class Outcome {
    Arrived,
    NotSent, // no key that pastes
    KeyTaken,
    ClipboardLost,
    NotTaken, // the keys were pressed, and the target has not asked for the data
    Unsure, // somebody has asked, and perhaps it was not the target
    MaybeElsewhere // the keys were pressed, and perhaps another window got them; whoever asks proves nothing
};

// What the user is to know of it; empty if the entry has arrived.
QString pasteWords(Outcome outcome, EntryType type, PasteKeys keys, const Wording& wording);
// When the entry is only copied for this window.
QString copiedWords(const std::optional<Target>& target, const Wording& wording);

// Who has asked for the data.
enum class ReaderIs {
    Target,
    Other,  // does not count
    Unknown, // counts, because the target may hide its open files
    Unproved // the same on GNOME, where a clipboard manager may have asked as well: the time decides
};

struct PasteRequest {
    Target target;
    EntryType type = EntryType::Text;
    PasteKeys keys = PasteKeys::CtrlV;
};

// Puts a copied entry into another program by pressing its keys for pasting. One at a time; every step has a limit, and
// in doubt no key is pressed.
class Paste : public QObject {
    Q_OBJECT
public:
    explicit Paste(PasteDesktop& desktop, const PasteTimings& timings = {}, QObject* parent = nullptr);
    ~Paste() override;

    // How to find out who asks: before the keys the first is called with the target's process, for each request the second.
    // Its answer may come later. The second may be called in another thread, see requested(). Without them every request is one of the target.
    using FindReader = std::function<void(std::function<void(ReaderIs)>)>;
    void findReaderWith(std::function<void(qint64)> prepare, FindReader find);
    // Whether a request at this time comes from the target although nobody could find out who it was. Both by monotonicNow().
    using ProveByTime = std::function<bool(qint64 askedAt, qint64 pressedAt)>;
    void proveWith(ProveByTime prove) { m_prove = std::move(prove); }

    // At the choice, while the entry is being copied. A paste that is still on its way ends without a word.
    // Returns its number, by which one of several windows knows its own.
    quint64 begin(const PasteRequest& request, std::function<bool()> areKeysReleasedInWindow);
    quint64 run() const { return m_run; } // another one after each end()
    void copied(); // the entry is on the clipboard now
    // The window has lost the keyboard by itself: nothing is closed or made active any more.
    void windowClosed();
    // Somebody asks for the entry, and gets so much as soon as this returns. In whichever thread that is: newer versions
    // of KGuiAddons have one of their own for it. So whoever connects this does it directly.
    void requested(qint64 bytes);
    void end(); // releases every key, says nothing
    // The same by somebody who has not begun it. Its owner is told if it has not got as far as the keys.
    void takeOver();
    const PasteRequest& request() const { return m_request; } // the last one
    // Whether keys are on their way or were a moment ago. What is called by a key combination then may have been called
    // by them.
    bool mayHavePressed() const;
    bool isBusy() const { return m_step != Step::Idle && m_step != Step::Late; }

signals:
    void closeWindow(); // now, before the keys
    void takenOver(); // nothing more comes of it, the entry is only copied
    void finished(clip::app::Outcome outcome);
    void takenLate(); // after NotTaken
    void readerUnknown(); // the entry is taken for arrived without knowing who has asked

private:
    enum class Step { Idle, Waiting, Sending, Proof, Late };

    struct Asked {
        quint64 number;
        qint64 at;
        std::optional<ReaderIs> reader; // none: still looked for
    };

    bool isExpecting();
    void readerFound(quint64 number, ReaderIs reader);
    void judge(bool isLimitReached = false);
    void askReleased();
    void proceed();
    void sent(const Sent& sent);
    void limitReached();
    void finish(Outcome outcome);

    PasteDesktop& m_desktop;
    const PasteTimings m_timings;
    Step m_step = Step::Idle;
    quint64 m_run = 0; // what belongs to an earlier one means nothing
    PasteRequest m_request;
    std::function<bool()> m_areKeysReleasedInWindow;
    QDeadlineTimer m_end;
    bool m_isReleased = false;
    bool m_isKeyFree = false; // or the desktop has not said so in time
    bool m_isCopied = false;
    bool m_isWindowClosed = false;
    qint64 m_pressedAt = 0;
    std::optional<qint64> m_keysUpAt; // the last ones, by monotonicNow()
    qint64 m_heldMs = 0; // from then until every key was up
    QPointer<const QObject> m_entry; // that is to be pasted
    QList<Asked> m_asked; // since the keys were begun
    std::atomic<quint64> m_lastAsked = 0;
    std::function<void(qint64)> m_prepareReader;
    FindReader m_findReader;
    ProveByTime m_prove;
    QTimer m_limit;
    QTimer m_again;
};

} // namespace clip::app
