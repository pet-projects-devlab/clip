#pragma once

#include "paste_desktop.hpp"
#include "wording.hpp"

#include "clip/history_store.hpp"

namespace clip::app {

enum class Outcome {
    Arrived,
    NotSent, // no key that pastes
    KeyTaken,
    ClipboardLost,
    NotTaken // the keys were pressed, and the target has not asked for the data
};

// What the user is to know of it; empty if the entry has arrived.
QString pasteWords(Outcome outcome, EntryType type, PasteKeys keys, const Wording& wording);
// When the entry is only copied for this window.
QString copiedWords(const std::optional<Target>& target, const Wording& wording);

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

    // At the choice, while the entry is being copied. A paste that is still on its way ends without a word.
    void begin(const PasteRequest& request, std::function<bool()> areKeysReleasedInWindow);
    void copied(); // the entry is on the clipboard now
    // The window has lost the keyboard by itself: nothing is closed or made active any more.
    void windowClosed();
    // Somebody asks for the entry, and gets so much as soon as this returns.
    void requested(qint64 bytes);
    void end(); // releases every key, says nothing
    const PasteRequest& request() const { return m_request; } // the last one
    bool isBusy() const { return m_step != Step::Idle && m_step != Step::Late; }

signals:
    void closeWindow(); // now, before the keys
    void finished(clip::app::Outcome outcome);
    void takenLate(); // after NotTaken

private:
    enum class Step { Idle, Waiting, Sending, Proof, Late };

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
    qint64 m_lastRequest = 0;
    QTimer m_limit;
    QTimer m_again;
};

} // namespace clip::app
