#include "plain_paste.hpp"
#include "clipboard.hpp"
#include "offered_entry.hpp"

#include <memory>
#include <utility>

namespace clip::app {

namespace {

constexpr int limitMs = 3'000; // of everything until the text is on the clipboard

} // namespace

PlainPaste::PlainPaste(HistoryService& service, Recording& recording, PasteDesktop& desktop, Paste& paste, const Wording& wording,
                       const Desktop& clipboard)
    : m_service(service), m_recording(recording), m_desktop(desktop), m_paste(paste), m_wording(wording), m_clipboard(clipboard)
{
    connect(&m_service, &HistoryService::opened, this, [this] { m_outdated = OfferedEntry::current(); });
    connect(&m_paste, &Paste::finished, this, &PlainPaste::finished);
    connect(&m_paste, &Paste::takenLate, this, [this] {
        if (std::exchange(m_isLastNotTaken, false) && !isOver(m_run))
            m_notification.withdraw();
    });
}

void PlainPaste::start()
{
    if (m_paste.mayHavePressed())
        return; // its own keys may have called this
    m_paste.takeOver();
    m_isPasting = m_isCopied = m_isLastNotTaken = false;
    m_entry.reset();
    m_end = QDeadlineTimer(limitMs);
    m_run = m_paste.run();
    m_isAtWork = true;
    m_desktop.askActive([that = QPointer(this), run = m_run](const std::optional<Target>& target) {
        if (that && !that->isOver(run))
            that->begin(target);
    });
}

void PlainPaste::begin(const std::optional<Target>& target)
{
    m_words = copiedWords(target, m_wording);
    m_isPasting = target && target->canPaste;
    if (m_isPasting) {
        m_run = m_paste.begin({*target, EntryType::Text, target->keys}, [] { return true; });
        m_paste.windowClosed(); // there is none
    }
    look();
}

// What is on the clipboard now. Asked again after its entry has been read, because somebody may have copied meanwhile.
void PlainPaste::look()
{
    const auto answered = [this, run = m_run, isAnswered = std::make_shared<bool>(false)](bool isInTime) {
        if (std::exchange(*isAnswered, true) || isOver(run))
            return;
        if (!isInTime) {
            refuse(m_wording(text::copyNotInHistory));
            return;
        }
        if (const OfferedEntry* own = OfferedEntry::current()) {
            found(own == m_outdated.data() ? std::nullopt : std::optional(own->id()));
            return;
        }
        m_recording.presentEntry(this, [this, run](const Recording::Present& present) {
            if (isOver(run))
                return;
            if (present.isRefillUnread)
                refuse(m_wording(text::refillUnread));
            else
                found(present.entry);
        });
    };
    QTimer::singleShot(m_clipboard.limitMs, this, [answered] { answered(false); });
    // A copy made before the call is known then.
    if (!m_clipboard.ask([that = QPointer(this), answered] {
            if (that)
                answered(true);
        }))
        answered(false);
}

void PlainPaste::found(std::optional<qint64> id)
{
    if (!id || m_end.hasExpired()) {
        refuse(m_wording(text::copyNotInHistory));
        return;
    }
    if (!m_entry || m_entry->summary.id != *id) {
        m_service.copySource(*id, this, [this, run = m_run](const Result<Entry>& read) {
            if (isOver(run))
                return;
            if (!read) {
                refuse(read.error() == StoreError::NotFound ? m_wording(text::copyNotInHistory)
                                                           : copyFailure({CopyOutcome::Result::NotRead, read.error(), {}}, m_wording));
                return;
            }
            m_entry = read.value();
            look();
        });
        return;
    }
    std::unique_ptr<QMimeData> data = plainClipboardDataOf(*m_entry);
    if (!data) {
        refuse(m_wording(text::noPlainText));
        return;
    }
    m_offered = data.get();
    OfferedEntry::offer(std::move(data));
    confirmCopy(this, m_clipboard, [this, run = m_run](bool isThere) {
        if (!isOver(run))
            copied(isThere && m_offered && OfferedEntry::current() == m_offered.data()); // not another one of Clip
    });
}

void PlainPaste::copied(bool isThere)
{
    if (!isThere) {
        refuse(copyFailure({CopyOutcome::Result::Refused, {}, {}}, m_wording));
        return;
    }
    m_isCopied = true;
    m_isAtWork = false;
    if (!m_isPasting) {
        m_notification.show(m_words);
        return;
    }
    if (const OfferedEntry* entry = OfferedEntry::current())
        connect(entry, &OfferedEntry::asked, &m_paste, &Paste::requested, Qt::DirectConnection);
    m_paste.copied();
}

void PlainPaste::refuse(const QString& words)
{
    m_paste.end();
    m_isPasting = m_isAtWork = false;
    m_notification.show(words);
}

void PlainPaste::finished(Outcome outcome)
{
    if (!m_isPasting || isOver(m_run))
        return;
    m_isPasting = false;
    m_words = pasteWords(outcome, EntryType::Text, m_paste.request().keys, m_wording);
    if (!m_isCopied)
        return; // it is told when the text is on the clipboard
    m_isLastNotTaken = outcome == Outcome::NotTaken;
    if (!m_words.isEmpty())
        m_notification.show(m_words);
}

} // namespace clip::app
