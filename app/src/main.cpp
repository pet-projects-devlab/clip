#include "process.hpp"
#include "program.hpp"

#include <QApplication>

int main(int argc, char** argv)
{
    clip::handover::switchOffCrashDumps();
    const QApplication app(argc, argv);
    using Show = clip::app::ClipApp::Show;
    return clip::app::runClip(QApplication::arguments().contains(QStringLiteral("--background")) ? Show::Nothing : Show::Window);
}
