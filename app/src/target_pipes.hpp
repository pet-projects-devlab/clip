#pragma once

#include "process.hpp"

#include <QByteArray>
#include <QSet>

#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace clip::app {

// Tells on GNOME whether a request for the clipboard comes from the program that is pasted into. Every request reaches
// Clip from GNOME Shell, but the program that wants the data opens a new pipe for it.
class TargetPipes {
public:
    enum class Look {
        New,       // the process, or one that was below it, has a pipe that was not there before
        None,
        Unreadable // its files cannot be looked at, it has ended, or that took too long
    };

    // For the tests: `delayMs`, so much longer every look takes, `proc` instead of the real folder, and `noteDelayMs`, so much
    // longer the preparation takes.
    explicit TargetPipes(int delayMs = handover::timeFor("target-pipes", 0), QByteArray proc = "/proc",
                         int noteDelayMs = handover::timeFor("target-pipes-before", 0));
    ~TargetPipes();

    // Before the keys: notes the process, those below it and their pipes. Takes some ms, at most 300.
    void prepare(qint64 pid);
    // While a request is being answered, because the pipe is there only until the data has gone. Takes at most 100 ms.
    Look look();

private:
    struct Process {
        qint64 pid = 0;
        QByteArray started; // tells it from a later one with the same number
    };
    struct Noted {
        std::vector<Process> processes; // the first is the target
        QSet<quint64> pipes;
    };
    struct Job {
        int number = 0;
        std::optional<qint64> pid; // to be noted, else it is a look
    };

    std::optional<Process> processAt(qint64 pid, qint64* parent = nullptr) const;
    std::optional<QSet<quint64>> pipesOf(const Process& process) const;
    std::optional<Noted> noted(qint64 pid) const;
    Look lookAt(const Noted& before) const;

    bool finish(std::optional<qint64> pid, int limitMs, std::unique_lock<std::mutex>& lock);
    void work(const std::stop_token& stop);

    const int m_delayMs, m_noteDelayMs;
    const QByteArray m_proc;

    std::mutex m_mutex; // for all that follows
    std::condition_variable_any m_hasWork;
    std::condition_variable m_hasResult;
    std::optional<Job> m_job;
    int m_asked = 0; // the number of the last job
    int m_done = 0;
    bool m_isPrepared = false;
    Look m_result = Look::Unreadable;
    std::jthread m_thread; // the last member, so that it ends first
};

} // namespace clip::app
