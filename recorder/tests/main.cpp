#include "program.hpp"

#include <catch2/catch_session.hpp>

#include <QApplication>
#include <QSocketNotifier>
#include <QTemporaryDir>

#include <unistd.h>

namespace {

int runAsQuittingClip(int argc, char** argv)
{
    const QApplication app(argc, argv);
    QSocketNotifier input(0, QSocketNotifier::Read);
    return clip::app::runClip(clip::app::ClipApp::Show::Nothing, [&](clip::app::ClipApp& program) {
        QObject::connect(&input, &QSocketNotifier::activated, &program, [&] {
            input.setEnabled(false);
            char letter = 0;
            if (::read(0, &letter, 1) == 1) // not at the end of the input, as in one that was started again
                program.quit();
        });
    });
}

} // namespace

// Runs all cases inside one QApplication on the test display, away from the user's files.
int main(int argc, char** argv)
{
    if (QByteArray(argv[0]).endsWith("/clip"))
        return runAsQuittingClip(argc, argv);
    const QTemporaryDir home;
    if (!home.isValid())
        return 1;
    qputenv("QT_QPA_PLATFORM", "xcb");
    qputenv("HOME", home.path().toUtf8());
    for (const char* folder : {"XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_STATE_HOME"})
        qputenv(folder, (home.path() + u'/' + QString::fromLatin1(folder)).toUtf8());
    int qtArgc = 1;
    const QApplication app(qtArgc, argv);
    return Catch::Session().run(argc, argv);
}
