#include "late_readers.hpp"

namespace clip::app {

void LateReaders::offered(qint64 now)
{
    conclude(now);
    m_offeredAt = now;
}

void LateReaders::request(qint64 now, bool isTargets)
{
    conclude(now);
    if (m_offeredAt && !isTargets && now - *m_offeredAt > atOnceMs)
        m_state = State::Somebody;
}

void LateReaders::lost(qint64 now)
{
    conclude(now);
    m_offeredAt.reset();
}

void LateReaders::ambiguous()
{
    m_offeredAt.reset();
}

LateReaders::State LateReaders::state(qint64 now) const
{
    LateReaders then = *this;
    then.conclude(now);
    return then.m_state;
}

// Ends an observation that has lasted long enough.
void LateReaders::conclude(qint64 now)
{
    if (!m_offeredAt || now - *m_offeredAt < observationMs)
        return;
    if (m_state == State::Unknown)
        m_state = State::Nobody;
    m_offeredAt.reset();
}

} // namespace clip::app
