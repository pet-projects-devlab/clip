#pragma once

#include "handover.hpp"

#include <deque>

namespace clip::recorder {

// The copies that are not saved yet, the oldest first. They are nowhere but in memory.
class WaitingCopies {
public:
    static constexpr std::size_t maxCount = 1'000;
    static constexpr qint64 maxBytes = 256 * 1024 * 1024;

    // Returns how many of the oldest had to go for it.
    int add(const handover::Copy& copy);
    void settle(quint64 number);
    const std::deque<handover::Copy>& all() const { return m_copies; }

private:
    std::deque<handover::Copy> m_copies;
    qint64 m_bytes = 0;
};

} // namespace clip::recorder
