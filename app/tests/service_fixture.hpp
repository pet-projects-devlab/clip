#pragma once

#include "../../recorder/tests/eventually.hpp"
#include "history_service.hpp"
#include "printing.hpp"

#include <QSignalSpy>
#include <QTest>

#include <atomic>
#include <semaphore>
#include <thread>

namespace clip::test {

// Keeps the store's thread busy until it is let go.
class Occupied {
public:
    explicit Occupied(app::HistoryService& service)
    {
        // Waits until it holds, because a reading asked for right after this would overtake it.
        const auto holds = std::make_shared<std::binary_semaphore>(0);
        service.occupy([gate = m_gate, holds](HistoryStore*) {
            holds->release();
            gate->acquire();
        });
        REQUIRE(holds->try_acquire_for(std::chrono::seconds(10)));
    }
    ~Occupied() { release(); }
    void release()
    {
        if (!std::exchange(m_released, true))
            m_gate->release();
    }

private:
    std::shared_ptr<std::binary_semaphore> m_gate = std::make_shared<std::binary_semaphore>(0);
    bool m_released = false;
};

inline void openService(app::HistoryService& service)
{
    bool opened = false;
    service.open(&service, [&](const Result<app::Opening>& result) { opened = result.ok(); });
    REQUIRE(eventually([&] { return opened; }));
}

// Fills a history before the window or the service opens it.
template <class Action>
void prepare(const HistoryFile& file, Action action)
{
    const auto store = file.open();
    action(*store);
}

inline QStringList titles(const QList<EntrySummary>& entries)
{
    QStringList result;
    for (const EntrySummary& entry : entries)
        result << entry.title;
    return result;
}

} // namespace clip::test
