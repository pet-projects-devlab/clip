#pragma once

#include "process.hpp"
#include "version.hpp"

#include <QGuiApplication>
#include <qguiapplication_platform.h>

#include <cstdio>
#include <cstring>

namespace clip::handover {

// Nothing if Clip was built for a Qt in which this interface was another one.
inline wl_display* waylandConnection()
{
    const auto* wayland = qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>();
    return wayland && timeFor("connection", 1) != 0 ? wayland->display() : nullptr;
}

inline bool hasArgument(int argc, char** argv, const char* name)
{
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], name) == 0)
            return true;
    }
    return false;
}

// What `--check` says of one program; 0, or 3 if it does not fit the running Qt. Users pass this on, so it names no
// folder, person or computer, and what Qt itself has to say is dropped.
inline int checkQt(const char* program, int argc, char** argv)
{
    qInstallMessageHandler([](QtMsgType, const QMessageLogContext&, const QString&) {});
    // A display that cannot be reached counts as none.
    qputenv("QT_QPA_PLATFORM", qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY") ? "offscreen" : "wayland;offscreen");
    const QGuiApplication app(argc, argv);
    const bool isLookedAt = QGuiApplication::platformName().startsWith(u"wayland");
    const bool fits = !isLookedAt || waylandConnection();
    std::printf("%s %s\nbuilt with Qt %s, running Qt %s\nWayland: %s\n", program, version, builtWithQt, qVersion(),
                !isLookedAt ? "not looked at" : fits ? "fits" : "does not fit");
    std::fflush(stdout);
    return fits ? 0 : 3;
}

} // namespace clip::handover
