#pragma once

namespace clip::handover {

// How long something takes, in ms. In builds with the developer programs the tests can set other values in the
// environment variable CLIP_TEST_TIMES, as in "reading=3000,retry=1000".
int timeFor(const char* name, int normal);

// What waits in memory must not reach the disk. 1 instead of 0, because with 0 the content would still go to a crash
// handler that reads from a pipe.
void switchOffCrashDumps();

} // namespace clip::handover
