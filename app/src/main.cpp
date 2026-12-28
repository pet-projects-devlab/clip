#include "process.hpp"
#include "program.hpp"
#include "self_check.hpp"

int main(int argc, char** argv)
{
    clip::handover::switchOffCrashDumps();
    if (const auto result = clip::app::selfCheck(argc, argv))
        return *result;
    return clip::app::runClip(argc, argv);
}
