#include "process.hpp"
#include "program.hpp"

#include <QApplication>

int main(int argc, char** argv)
{
    clip::handover::switchOffCrashDumps();
    const QApplication app(argc, argv);
    using Show = clip::app::ClipApp::Show;
    const QStringList arguments = QApplication::arguments();
    return clip::app::runClip(arguments.contains(QStringLiteral("--quick"))        ? Show::Quick
                                  : arguments.contains(QStringLiteral("--paste-plain")) ? Show::PastePlain
                                  : arguments.contains(QStringLiteral("--background"))  ? Show::Nothing
                                                                                        : Show::Window);
}
