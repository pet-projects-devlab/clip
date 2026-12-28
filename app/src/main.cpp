#include "process.hpp"
#include "program.hpp"
#include "self_check.hpp"

#include <QApplication>

int main(int argc, char** argv)
{
    clip::handover::switchOffCrashDumps();
    if (const auto result = clip::app::selfCheck(argc, argv))
        return *result;
    const QApplication app(argc, argv);
    using Show = clip::app::ClipApp::Show;
    const QStringList arguments = QApplication::arguments();
    // The settings win, because somebody waits for them.
    return clip::app::runClip(arguments.contains(QStringLiteral("--settings"))            ? Show::Settings
                                  : arguments.contains(QStringLiteral("--quick"))       ? Show::Quick
                                  : arguments.contains(QStringLiteral("--paste-plain")) ? Show::PastePlain
                                  : arguments.contains(QStringLiteral("--background"))  ? Show::Nothing
                                                                                        : Show::Window);
}
