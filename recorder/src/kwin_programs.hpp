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
    };

    // Only the KWin that is this process, or its child, is asked: another session of the user may have one too.
    explicit KWinPrograms(qint64 compositorPid) : KWinPrograms(compositorPid, Times()) {}
    KWinPrograms(qint64 compositorPid, const Times& times);
    ~KWinPrograms();

    bool isWorking() const;
    // For a copy that was made at this moment or later. The answer waits for KWin, at most until 100 ms from now.
    std::function<FoundProgram()> ask(ActivePrograms::Time from);
    // Runs this in the thread that takes the reports. For tests.
    void occupy(std::function<void()> action);

private:
    class Worker;
    struct Shared;

    const Times m_times;
    const QString m_busName;
    const std::shared_ptr<Shared> m_shared;
    QThread m_thread;
    Worker* m_worker;
};

} // namespace clip::recorder
