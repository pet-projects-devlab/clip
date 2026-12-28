#include "paste.hpp"

#include <algorithm>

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

void Paste::begin(const PasteRequest& request, std::function<bool()> areKeysReleasedInWindow)
{
    end();
    m_request = request;
    m_areKeysReleasedInWindow = std::move(areKeysReleasedInWindow);
    m_end = QDeadlineTimer(m_timings.choiceMs, Qt::PreciseTimer);
    m_isReleased = m_isKeyFree = m_isCopied = m_isWindowClosed = false;
    m_pressedAt = m_lastRequest = 0;
    m_step = Step::Waiting;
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
}

void Paste::copied()
{
    m_isCopied = true;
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
    m_step = Step::Sending;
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
    case Sent::Result::Done: break;
    }
    m_pressedAt = sent.pressedAt;
    if (m_lastRequest >= m_pressedAt) {
        finish(Outcome::Arrived);
        return;
    }
    m_step = Step::Proof;
    const qint64 passedMs = (monotonicNow() - m_pressedAt) / 1'000;
    m_limit.start(static_cast<int>(std::max<qint64>(0, m_timings.limitMs - passedMs)));
}

void Paste::requested(qint64 bytes)
{
    m_lastRequest = monotonicNow();
    if (m_step == Step::Sending) {
        if (bytes > pipeSize)
            m_desktop.releaseEarly();
    } else if (m_step == Step::Proof) {
        finish(Outcome::Arrived);
    } else if (m_step == Step::Late) {
        m_step = Step::Idle;
        if (m_lastRequest - m_pressedAt <= m_timings.lateMs * 1'000LL)
            emit takenLate();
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
            if (run == m_run && m_step == Step::Proof)
                finish(Outcome::NotTaken);
        };
        m_desktop.askReleased([decide](bool) { decide(); });
        QTimer::singleShot(m_timings.limitMs, this, decide); // if the desktop does not answer
    }
}

void Paste::finish(Outcome outcome)
{
    m_limit.stop();
    m_again.stop();
    m_step = outcome == Outcome::NotTaken ? Step::Late : Step::Idle;
    emit finished(outcome);
}

void Paste::end()
{
    ++m_run;
    m_step = Step::Idle;
    m_limit.stop();
    m_again.stop();
    m_desktop.cancel();
}

} // namespace clip::app
