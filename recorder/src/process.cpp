#include "process.hpp"

#include <QByteArray>
#include <QList>

#include <algorithm>

#include <sys/resource.h>

namespace clip::handover {

int timeFor([[maybe_unused]] const char* name, int normal)
{
#ifdef CLIP_TEST_TIMES
    for (const QByteArray& setting : qgetenv("CLIP_TEST_TIMES").split(',')) {
        if (setting.startsWith(QByteArray(name) + '='))
            return setting.mid(setting.indexOf('=') + 1).toInt();
    }
#endif
    return normal;
}

void switchOffCrashDumps()
{
    rlimit cores{};
    ::getrlimit(RLIMIT_CORE, &cores);
    cores.rlim_max = std::min<rlim_t>(cores.rlim_max, 1);
    cores.rlim_cur = cores.rlim_max;
    ::setrlimit(RLIMIT_CORE, &cores);
}

} // namespace clip::handover
