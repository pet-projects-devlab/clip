#include "paste.hpp"
#include "offered_entry.hpp"

#include <QThread>

#include <algorithm>
#include <cstdio>
#include <utility>

namespace clip::app {

namespace {

constexpr qint64 pipeSize = 4'096; // so much always fits, so handing it over never waits

QString nameOf(PasteKeys keys)
{
    switch (keys) {
    case PasteKeys::CtrlV: return QStringLiteral("Ctrl+V");
    case PasteKeys::CtrlShiftV: return QStringLiteral("Ctrl+Shift+V");
    case PasteKeys::CtrlShiftInsert: return QStringLiteral("Ctrl+Shift+Insert");
    }
    return {};
}

} // namespace

QString pasteWords(Outcome outcome, EntryType type, PasteKeys keys, const Wording& wording)
{
    switch (outcome) {
    case Outcome::Arrived: return {};
    case Outcome::KeyTaken: return wording(text::pasteKeyTaken, nameOf(keys));
    case Outcome::ClipboardLost: return wording(text::clipboardLost);
    case Outcome::NotTaken:
        if (type == EntryType::Image)
            return wording(text::picturesNotTaken);
        if (type == EntryType::Files)
            return wording(text::filesNotTaken);
        break;
    case Outcome::Unsure: return wording(type == EntryType::Text || type == EntryType::Link ? text::textUnsure : text::entryUnsure, nameOf(keys));
    case Outcome::MaybeElsewhere: return wording(type == EntryType::Text || type == EntryType::Link ? text::textElsewhere : text::entryElsewhere);
    case Outcome::NotSent: break;
    }
    return wording(text::copiedPress, nameOf(keys));
}

QString copiedWords(const std::optional<Target>& target, const Wording& wording)
{
    if (target && !target->canPaste)
        return wording(text::copiedOwnCommand);
    return wording(text::copiedPress, nameOf(target ? target->keys : PasteKeys::CtrlV));
}

Paste::Paste(PasteDesktop& desktop, const PasteTimings& timings, QObject* parent) : QObject(parent), m_desktop(desktop), m_timings(timings)
{
    m_limit.setSingleShot(true);
    connect(&m_limit, &QTimer::timeout, this, &Paste::limitReached);
    m_again.setSingleShot(true);
    m_again.setInterval(m_timings.againMs);
    connect(&m_again, &QTimer::timeout, this, &Paste::askReleased);
}

Paste::~Paste() { end(); }

void Paste::findReaderWith(std::function<void(qint64)> prepare, FindReader find)
{
    m_prepareReader = std::move(prepare);
    m_findReader = std::move(find);
}

quint64 Paste::begin(const PasteRequest& request, std::function<bool()> areKeysReleasedInWindow)
{
    end();
    m_request = request;
    m_areKeysReleasedInWindow = std::move(areKeysReleasedInWindow);
    m_end = QDeadlineTimer(m_timings.choiceMs, Qt::PreciseTimer);
    m_isReleased = m_isKeyFree = m_isCopied = m_isWindowClosed = false;
    m_pressedAt = m_heldMs = 0;
    m_asked.clear();
    m_step = Step::Waiting;
    const quint64 begun = m_run;
    m_limit.start(m_timings.limitMs);
    m_desktop.askTaken(request.keys, [this, run = m_run](bool isTaken) {
        if (run != m_run || m_step != Step::Waiting)
            return;
        if (isTaken) {
            finish(Outcome::KeyTaken);
            return;
        }
        m_isKeyFree = true;
        proceed();
    });
    if (m_step == Step::Waiting)
        askReleased();
    return begun;
}

void Paste::copied()
{
    m_isCopied = true;
    m_entry = OfferedEntry::current();
    proceed();
}

void Paste::windowClosed()
{
    m_isWindowClosed = true;
}

void Paste::askReleased()
{
    m_desktop.askReleased([this, run = m_run](bool isReleased) {
        if (run != m_run || m_step != Step::Waiting || m_isReleased)
            return;
        // A window without the keyboard does not hear of a release.
        if (!isReleased || (!m_isWindowClosed && !m_areKeysReleasedInWindow())) {
            m_again.start();
            return;
        }
        m_isReleased = true;
        proceed();
    });
}

void Paste::proceed()
{
    if (m_step != Step::Waiting || !m_isReleased || !m_isKeyFree)
        return;
    m_limit.stop();
    if (!m_isCopied)
        return; // copying has a limit of its own
    const quint64 run = m_run;
    if (!m_isWindowClosed) {
        emit closeWindow();
        if (run != m_run)
            return;
    }
    if (m_end.hasExpired()) {
        finish(Outcome::NotSent);
        return;
    }
    if (OfferedEntry::current() != m_entry.data()) { // Clip itself may have copied something else
        finish(Outcome::ClipboardLost);
        return;
    }
    m_step = Step::Sending;
    if (m_prepareReader)
        m_prepareReader(m_request.target.pid);
    if (!m_isWindowClosed)
        m_desktop.activate(m_request.target);
    m_desktop.send(m_request.target, m_request.keys, m_end, [this, run](const Sent& result) {
        if (run == m_run)
            sent(result);
    });
}

void Paste::sent(const Sent& sent)
{
    switch (sent.result) {
    case Sent::Result::NotSent: finish(Outcome::NotSent); return;
    case Sent::Result::ClipboardLost: finish(Outcome::ClipboardLost); return;
    case Sent::Result::KeyTaken: finish(Outcome::KeyTaken); return;
    case Sent::Result::Unsure: finish(Outcome::MaybeElsewhere); return;
    case Sent::Result::Done: break;
    }
    m_pressedAt = sent.pressedAt;
    m_keysUpAt = monotonicNow();
    m_heldMs = (monotonicNow() - m_pressedAt) / 1'000;
    m_step = Step::Proof;
    judge();
    if (m_step != Step::Proof)
        return;
    const qint64 passedMs = (monotonicNow() - m_pressedAt) / 1'000;
    m_limit.start(static_cast<int>(std::max<qint64>(0, m_timings.limitMs - passedMs)));
}

// Whether a request can still mean something.
bool Paste::isExpecting()
{
    if (m_step == Step::Late && monotonicNow() > m_pressedAt + m_timings.lateMs * 1'000LL)
        m_step = Step::Idle; // nobody is looked for any more
    return m_step == Step::Sending || m_step == Step::Proof || m_step == Step::Late;
}

void Paste::requested(qint64 bytes)
{
    const bool isOwnThread = QThread::currentThread() == thread();
    if (isOwnThread && !isExpecting())
        return;
    const quint64 number = ++m_lastAsked;
    const auto note = [this, number, at = monotonicNow()] {
        if (isExpecting())
            m_asked << Asked{number, at, std::nullopt};
    };
    if (isOwnThread)
        note();
    else
        QMetaObject::invokeMethod(this, note, Qt::QueuedConnection);
    // At once here, else as an event behind the one above.
    const auto found = [this, number](ReaderIs reader) {
        QMetaObject::invokeMethod(this, [this, number, reader] { readerFound(number, reader); });
    };
    if (m_findReader)
        m_findReader(found); // first, because the pipe is open only now
    else
        found(ReaderIs::Target);
    if (isOwnThread && m_step == Step::Sending && bytes > pipeSize) // else this thread is not held up
        m_desktop.releaseEarly();
}

void Paste::readerFound(quint64 number, ReaderIs reader)
{
    for (Asked& one : m_asked) {
        if (one.number == number) {
            one.reader = reader;
            judge();
            return;
        }
    }
}

// Whether a request counts by now. At the limit one whose program is still looked for is as good as one that cannot be found.
void Paste::judge(bool isLimitReached)
{
    if (m_step != Step::Proof && m_step != Step::Late)
        return;
    const qint64 end = m_pressedAt + m_timings.lateMs * 1'000LL;
    for (const Asked& one : std::as_const(m_asked)) {
        if (one.at < m_pressedAt || one.at > end || one.reader == ReaderIs::Other || (!one.reader && !isLimitReached))
            continue;
        if (one.reader == ReaderIs::Unproved) {
            if (m_step == Step::Late)
                continue; // much too late to prove anything
            finish(m_prove && m_prove(one.at, m_pressedAt) ? Outcome::Arrived : Outcome::Unsure);
            return;
        }
        const bool isUnknown = one.reader != ReaderIs::Target;
        if (m_step == Step::Late) {
            m_step = Step::Idle;
            emit takenLate();
        } else {
            finish(Outcome::Arrived);
        }
        if (isUnknown)
            emit readerUnknown();
        return;
    }
}

void Paste::limitReached()
{
    if (m_step == Step::Waiting) {
        if (!m_isReleased) {
            finish(Outcome::NotSent);
            return;
        }
        m_isKeyFree = true; // not known, so the keys are tried
        proceed();
    } else if (m_step == Step::Proof) {
        // Clip may have been held up by handing over something, and a request may wait behind it.
        const auto decide = [this, run = m_run] {
            if (run != m_run || m_step != Step::Proof)
                return;
            judge(true);
            if (m_step == Step::Proof) // a program without the keyboard may read later, so nobody is told to press the keys again
                finish(m_desktop.hasLeftTarget() ? Outcome::Unsure : Outcome::NotTaken);
        };
        m_desktop.askReleased([decide](bool) { decide(); });
        QTimer::singleShot(m_timings.limitMs, this, decide); // if the desktop does not answer
    }
}

void Paste::finish(Outcome outcome)
{
    if (handover::timeFor("log", 0) != 0)
        std::fprintf(stderr, "clip: paste program=%s outcome=%d requests=%d held=%lld ms\n", qUtf8Printable(m_request.target.program),
                     static_cast<int>(outcome), static_cast<int>(m_asked.size()), static_cast<long long>(m_heldMs));
    m_limit.stop();
    m_again.stop();
    m_step = outcome == Outcome::NotTaken ? Step::Late : Step::Idle;
    emit finished(outcome);
}

bool Paste::mayHavePressed() const
{
    return m_step == Step::Sending || m_step == Step::Proof || (m_keysUpAt && monotonicNow() < *m_keysUpAt + m_timings.ownKeysMs * qint64{1'000});
}

void Paste::takeOver()
{
    if (m_step == Step::Waiting)
        emit takenOver();
    end();
}

void Paste::end()
{
    ++m_run;
    if (m_step == Step::Sending)
        m_keysUpAt = monotonicNow();
    m_step = Step::Idle;
    m_limit.stop();
    m_again.stop();
    m_desktop.cancel();
}

} // namespace clip::app
