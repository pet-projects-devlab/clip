#include "waiting_copies.hpp"

#include <algorithm>

namespace clip::recorder {

namespace {

qint64 sizeOf(const handover::Copy& copy)
{
    qint64 size = 0;
    for (const Format& format : copy.entry.formats)
        size += format.data.size();
    for (const FileDetails& file : copy.entry.files)
        size += file.uri.size();
    return size;
}

} // namespace

int WaitingCopies::add(const handover::Copy& copy)
{
    m_copies.push_back(copy);
    m_bytes += sizeOf(copy);
    int dropped = 0;
    for (; (m_bytes > maxBytes && m_copies.size() > 1) || m_copies.size() > maxCount; ++dropped) {
        m_bytes -= sizeOf(m_copies.front());
        m_copies.pop_front();
    }
    return dropped;
}

void WaitingCopies::settle(quint64 number)
{
    const auto copy = std::ranges::find(m_copies, number, &handover::Copy::number);
    if (copy == m_copies.end())
        return;
    m_bytes -= sizeOf(*copy);
    m_copies.erase(copy);
}

} // namespace clip::recorder
