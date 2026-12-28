#pragma once

#include "active_programs.hpp"

#include <QString>
#include <QThread>

#include <functional>
#include <memory>

namespace clip::recorder {

// Names the program whose window is active under KWin. A small script in KWin reports it, which is loaded here and
// removed at the end. Works in a thread of its own, so the reports are taken while the clipboard is read.
class KWinPrograms {
public:
    struct Times { // in ms
        int loadAgainMs = 200;
        int reportMs = 2'000; // until the script must have reported
        int answerMs = 100; // of KWin at a copy
        int endMs = 200;
        int firstReportMs = 1'000; // since the start, for the first report
    };

    // Only the KWin that is this process, or its child, is asked: another session of the user may have one too.
    explicit KWinPrograms(qint64 compositorPid) : KWinPrograms(compositorPid, Times()) {}
    // The listener gets each change of isWorking(), in the thread that takes the reports.
    KWinPrograms(qint64 compositorPid, const Times& times, std::function<void(bool)> workingChanged = {});
    ~KWinPrograms();

    bool isWorking() const;
    enum class FirstReport { NotAwaited, Awaited };
    // For a copy that was made at this moment or later. The answer waits for KWin, at most until 100 ms from now. If KWin has
    // reported nothing since the start, it can wait for that too, only in the first second; it must be got while this lives.
    std::function<FoundProgram()> ask(ActivePrograms::Time from, FirstReport first = FirstReport::NotAwaited);
    // Runs this in the thread that takes the reports. For tests.
    void occupy(std::function<void()> action);

private:
    class Worker;
    struct Shared;

    const Times m_times;
    const QString m_busName;
    const std::shared_ptr<Shared> m_shared;
    const ActivePrograms::Time m_firstReportEnd;
    QThread m_thread;
    Worker* m_worker;
};

} // namespace clip::recorder
