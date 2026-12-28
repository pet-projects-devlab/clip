#include "paste_desktop.hpp"
#include "offered_entry.hpp"

#include <QThread>

#include <chrono>
#include <utility>

namespace clip::app {

namespace {

QList<PasteKey> partsOf(PasteKeys keys)
{
    switch (keys) {
    case PasteKeys::CtrlV: return {PasteKey::Ctrl, PasteKey::V};
    case PasteKeys::CtrlShiftV: return {PasteKey::Ctrl, PasteKey::Shift, PasteKey::V};
    case PasteKeys::CtrlShiftInsert: return {PasteKey::Ctrl, PasteKey::Shift, PasteKey::Insert};
    }
    return {};
}

} // namespace

qint64 monotonicNow()
{
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

KeyPasteDesktop::KeyPasteDesktop(const PasteTimings& timings) : m_timings(timings)
{
    m_limit.setSingleShot(true);
    m_limit.setInterval(m_timings.limitMs);
    connect(&m_limit, &QTimer::timeout, this, [this] { finish(Sent::Result::NotSent); });
    m_again.setInterval(m_timings.againMs);
    connect(&m_again, &QTimer::timeout, this, &KeyPasteDesktop::ask);
    m_next.setSingleShot(true);
    m_next.setTimerType(Qt::PreciseTimer);
    connect(&m_next, &QTimer::timeout, this, [this] {
        if (m_step == Step::Settling)
            ask();
        else if (m_pressedAt != 0)
            releaseNext();
        else
            pressNext();
    });
    connect(this, &PasteDesktop::changed, this, &KeyPasteDesktop::lookAtTarget);
}

void KeyPasteDesktop::send(const Target& target, PasteKeys keys, QDeadlineTimer end, std::function<void(Sent)> done)
{
    cancel();
    m_target = target;
    m_entry = OfferedEntry::current();
    m_end = end;
    m_done = std::move(done);
    m_toPress = partsOf(keys);
    m_pressedAt = 0;
    m_hasSettled = false;
    m_step = Step::Active;
    m_limit.start();
    m_again.start();
    ask();
}

bool KeyPasteDesktop::ownsClipboard() const
{
    return m_entry && OfferedEntry::current() == m_entry.data();
}

void KeyPasteDesktop::ask()
{
    if (m_isAsking)
        return;
    m_isAsking = true;
    check(m_target, QSet<PasteKey>(m_down.begin(), m_down.end()), [this, run = m_run](const Check& check) {
        if (run == m_run && m_isAsking) {
            m_isAsking = false;
            checked(check);
        }
    });
}

void KeyPasteDesktop::checked(const Check& check)
{
    if (!check.ownsClipboard) {
        finish(Sent::Result::ClipboardLost);
        return;
    }
    const bool isGood = check.isTargetActive && !check.isUserKeyDown;
    if (m_step == Step::Active) {
        if (!isGood)
            return; // asked again until the limit
        m_step = Step::Settling;
        m_again.stop();
        if (!std::exchange(m_hasSettled, true))
            m_limit.start();
        m_next.start(m_timings.settleMs);
    } else if (m_step == Step::Settling) {
        if (m_end.hasExpired()) {
            finish(Sent::Result::NotSent);
        } else if (isGood) {
            m_step = Step::Keys;
            m_limit.start();
            pressNext();
        } else {
            m_step = Step::Active;
            m_again.start();
        }
    } else if (m_step == Step::Keys) { // only V is left
        if (!isGood) {
            finish(Sent::Result::NotSent);
            return;
        }
        const PasteKey key = m_toPress.takeFirst();
        m_limit.stop();
        m_pressedAt = monotonicNow(); // before the key, so that no request can be older
        m_down << key;
        m_next.start(m_timings.gapMs);
        press(key);
    }
}

void KeyPasteDesktop::pressNext()
{
    if (m_toPress.size() == 1) {
        ask(); // V only if everything is still as it was
        return;
    }
    const PasteKey key = m_toPress.takeFirst();
    m_down << key;
    m_next.start(m_timings.gapMs);
    press(key);
}

void KeyPasteDesktop::releaseNext()
{
    if (!m_down.isEmpty())
        release(m_down.takeLast());
    if (m_down.isEmpty())
        finish(Sent::Result::Done);
    else
        m_next.start(m_timings.gapMs);
}

void KeyPasteDesktop::releaseAll()
{
    while (!m_down.isEmpty())
        release(m_down.takeLast());
}

// A key that is released does nothing in another window; one that stays down does.
void KeyPasteDesktop::lookAtTarget()
{
    if (m_step == Step::Active) {
        ask();
    } else if (m_step == Step::Keys) {
        const std::optional<Target> now = active();
        if (!now || now->window != m_target.window)
            finish(m_pressedAt != 0 ? Sent::Result::Done : Sent::Result::NotSent);
    }
}

void KeyPasteDesktop::releaseEarly()
{
    if (m_step != Step::Keys)
        return;
    if (m_pressedAt == 0) {
        finish(Sent::Result::NotSent);
        return;
    }
    m_next.stop();
    while (!m_down.isEmpty()) {
        release(m_down.takeLast());
        if (!m_down.isEmpty())
            QThread::msleep(static_cast<unsigned long>(m_timings.gapMs));
    }
    finish(Sent::Result::Done);
}

void KeyPasteDesktop::finish(Sent::Result result)
{
    const Sent sent{result, m_pressedAt};
    const auto done = std::exchange(m_done, {});
    cancel();
    if (done)
        done(sent);
}

void KeyPasteDesktop::cancel()
{
    ++m_run;
    m_step = Step::Idle;
    m_isAsking = false;
    m_done = {};
    for (QTimer* timer : {&m_limit, &m_again, &m_next})
        timer->stop();
    releaseAll();
}

} // namespace clip::app
