#pragma once

namespace clip::handover {

// How long something takes, in ms. In builds with the developer programs the tests can set other values in the
// environment variable CLIP_TEST_TIMES, as in "reading=3000,retry=1000".
int timeFor(const char* name, int normal);

} // namespace clip::handover
