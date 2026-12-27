#include "process.hpp"

#include <QByteArray>
#include <QList>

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

} // namespace clip::handover
