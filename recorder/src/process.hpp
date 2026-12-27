#pragma once

#include <QDeadlineTimer>

#include <deque>

namespace clip::handover {

// How long something takes, in ms. In builds with the developer programs the tests can set other values in the
// environment variable CLIP_TEST_TIMES, as in "reading=3000,retry=1000".
int timeFor(const char* name, int normal);

// What waits in memory must not reach the disk. 1 instead of 0, because with 0 the content would still go to a crash
// handler that reads from a pipe.
void switchOffCrashDumps();

// clip and clip-recorder start each other again, but not without end.
class RestartLimit {
public:
    // Whether another restart is allowed now; if so, it counts. At most 3 in 5 minutes.
    bool allows();
    void forget() { m_recent.clear(); }

private:
    std::deque<QDeadlineTimer> m_recent;
};

} // namespace clip::handover
