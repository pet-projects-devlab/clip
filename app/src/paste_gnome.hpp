#pragma once

#include "entry_copy.hpp"
#include "gnome_desktop.hpp"
#include "late_readers.hpp"
#include "paste.hpp"
#include "paste_rules.hpp"
#include "target_pipes.hpp"

#include <QMap>
#include <QPointer>
#include <QSet>

namespace clip::app {

// Pastes on GNOME: the extension checks and presses inside GNOME Shell. Here is what Clip knows of the windows, and
// which of them are targets.
class PasteGnome : public PasteDesktop {
    Q_OBJECT
public:
    // The installed programs; null as long as they are not known, and then nothing is pasted.
    using Entries = std::function<const recorder::DesktopEntries*()>;

    struct Timings {
        int startMs = handover::timeFor("first-window", 3'000); // so long after the start the extension is still waited for
        int activeMs = 500;  // until the extension has to tell the active window
    };

    // `ask`: as in entry_copy.hpp.
    PasteGnome(GnomeDesktop& desktop, Entries entries, const Timings& timings, Desktop ask = {});
    PasteGnome(GnomeDesktop& desktop, Entries entries) : PasteGnome(desktop, std::move(entries), Timings()) {}
    ~PasteGnome() override;

    Access access() const override;
    std::optional<Target> active() const override;
    void askActive(std::function<void(std::optional<Target>)> answer) override;
    std::optional<Target> lastUsed() const override;
    void activate(const Target&) override {} // the extension does it, after its first checks
    void askReleased(std::function<void(bool)> answer) override;
    void send(const Target& target, PasteKeys keys, QDeadlineTimer end, std::function<void(Sent)> done) override;
    void cancel() override;
    void releaseEarly() override;
    bool hasLeftTarget() const override;
    void programsKnown() override;

    // While a request for the entry on the clipboard is being answered: who has asked. Takes at most 100 ms.
    ReaderIs reader();
    // Whether a request whose program cannot be found out comes from the target, both by monotonicNow().
    bool isProvedByTime(qint64 askedAt, qint64 pressedAt) const;

private:
    std::optional<Target> targetOf(const ShellWindow& window) const;
    std::optional<Target> targetOf(quint64 number) const;
    void note(const ShellWindow& window);
    void windowActive(const ShellWindow& window);
    void windowGone(quint64 number);
    void forget();
    void request(const Target& target, PasteKeys keys, QDeadlineTimer end);
    void finish(Sent::Result result, qint64 pressedAt = 0);
    void entryOffered();
    void requested(bool isForFiles);
    ReaderIs find();
    void noteKeyboard();
    void connectionBroken();

    GnomeDesktop& m_desktop;
    const Entries m_entries;
    const Timings m_timings;
    const Desktop m_ask;
    bool m_isStarting = true;
    QMap<quint64, ShellWindow> m_windows; // that have been reported and have not gone
    quint64 m_active = 0;
    quint64 m_lastUsed = 0;
    QList<quint64> m_unjudged; // active before the programs were known, the last one at the end

    quint64 m_run = 0; // what belongs to an earlier one means nothing
    std::function<void(Sent)> m_done;
    bool m_isRequested = false; // and not answered
    std::optional<QDBusPendingCall> m_call; // that

    // Of the paste that was sent last.
    struct Sending {
        Target target;
        bool isX11 = false;
        qint64 since = 0; // the extension has been asked, by monotonicNow()
        bool hasAsked = false; // the target, for the data
        bool isThere = false; // the target has the keyboard, or has had it
        bool hasLeft = false; // and then another window or none
    };
    std::optional<Sending> m_sending;
    TargetPipes m_pipes;
    LateReaders m_late;
    bool m_isFiles = false; // what Clip offers
    qint64 m_offeredAt = 0;         // the entry on the clipboard, by monotonicNow()
    QPointer<const QObject> m_entry; // that
    bool m_isOffering = false;       // Clip, that entry or one that has gone
    std::optional<ReaderIs> m_found; // for the request that is being answered
    QSet<QString> m_unreadable;      // the programs that have been noted in the error output
};

} // namespace clip::app
