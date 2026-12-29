#include "late_readers.hpp"

namespace clip::app {

void LateReaders::offered(qint64 now, bool isFiles)
{
    conclude(now);
    m_isFiles = isFiles;
    m_offeredAt = now;
}

void LateReaders::request(qint64 now, bool isTargets, bool isForFiles)
{
    conclude(now);
    if (m_offeredAt && !isTargets && now - *m_offeredAt > atOnceMs)
        (isForFiles ? m_stateOfFiles : m_state) = State::Somebody;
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

LateReaders::State LateReaders::state(qint64 now, bool isFiles) const
{
    LateReaders then = *this;
    then.conclude(now);
    return isFiles && then.m_state != State::Somebody ? then.m_stateOfFiles : then.m_state;
}

// Ends an observation that has lasted long enough.
void LateReaders::conclude(qint64 now)
{
    if (!m_offeredAt || now - *m_offeredAt < observationMs)
        return;
    if (State& state = m_isFiles ? m_stateOfFiles : m_state; state == State::Unknown)
        state = State::Nobody;
    m_offeredAt.reset();
}

} // namespace clip::app
