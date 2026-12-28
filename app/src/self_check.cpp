#include "self_check.hpp"
#include "wayland_access.hpp"

#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>

#include <algorithm>

namespace clip::app {

namespace {

constexpr int answerMs = 5'000;

// Only what clip-recorder is expected to say is passed on.
int checkRecorder()
{
    const auto unfit = [](const QString& what) {
        std::printf("clip-recorder: %s\n", qPrintable(what));
        return 1;
    };
    // The folder of this file, also if it was started by another name.
    const QString file = QFileInfo(QStringLiteral("/proc/self/exe")).symLinkTarget().section(u'/', 0, -2) + "/clip-recorder";
    if (!QFileInfo::exists(file))
        return unfit("is missing");
    QProcess recorder;
    recorder.setStandardInputFile(QProcess::nullDevice());
    recorder.start(file, {"--check"});
    if (!recorder.waitForFinished(answerMs)) {
        const bool isSilent = recorder.state() != QProcess::NotRunning;
        recorder.kill();
        recorder.waitForFinished(1'000);
        return unfit(isSilent ? "does not answer" : "does not start");
    }
    const int code = recorder.exitCode();
    static const QRegularExpression expected(
        "\\Aclip-recorder ([0-9][0-9.]*)\n(built with Qt [0-9.]+, running Qt [0-9.]+\nWayland: (?:fits|does not fit|not looked at)\n)");
    const QRegularExpressionMatch answer = expected.match(QString::fromUtf8(recorder.readAllStandardOutput()));
    if (recorder.exitStatus() != QProcess::NormalExit || (code != 0 && code != 3) || !answer.hasMatch())
        return unfit("does not start");
    if (answer.captured(1) != QLatin1StringView(handover::version))
        return unfit("has another version, " + answer.captured(1));
    std::printf("clip-recorder %s\n%s", qPrintable(answer.captured(1)), qPrintable(answer.captured(2)));
    return code;
}

} // namespace

std::optional<int> selfCheck(int argc, char** argv)
{
    if (handover::hasArgument(argc, argv, "--version")) {
        std::printf("clip %s\n", handover::version);
        return 0;
    }
    if (!handover::hasArgument(argc, argv, "--check"))
        return std::nullopt;
    const int own = handover::checkQt("clip", argc, argv);
    const int recorder = checkRecorder();
    const int result = recorder == 1 ? 1 : std::max(own, recorder);
    std::printf("result: %s\n", result == 0 ? "ok" : result == 1 ? "clip and clip-recorder cannot work together"
                                                                 : "works, but does not fit the running Qt");
    return result;
}

} // namespace clip::app
