#pragma once

#include "process.hpp"

#include <QObject>
#include <QSet>

#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

namespace clip::app {

// The program that reads what Clip writes into a pipe.
struct Reader {
    enum class Kind {
        Target, // or a process below it
        KWin,   // which reads for the active X11 program
        Other,
        NotFound
    };
    Kind kind = Kind::NotFound;
    qint64 pid = 0;
};

bool isAtOrBelow(qint64 pid, qint64 ancestor); // of processes

// Finds out on Wayland who asks for the clipboard, by the open files of the user's processes. Nobody waits for it
// longer than a moment.
class ReaderLookup : public QObject {
    Q_OBJECT
public:
    using Answer = std::function<void(Reader)>;

    // `delayMs`: so much longer it takes, for the tests.
    explicit ReaderLookup(int delayMs = handover::timeFor("reader-lookup", 0), QObject* parent = nullptr);
    ~ReaderLookup() override;

    // Before the keys. A pipe that is open already is not the one that is looked for.
    void prepare(qint64 target);
    void setTarget(qint64 target); // only this
    // While a request is being answered, so that its pipe is open here. The answer comes at once or, if that would take
    // longer than 2 ms, later in the thread of this object. May be called in any thread.
    void find(Answer answer);

private:
    struct Search {
        bool isWaitedFor = true; // by find()
        std::optional<Reader> result; // while it is
        Answer answer;
    };
    struct Job {
        std::optional<qint64> newTarget; // else a pipe is looked for
        quint64 pipe = 0;
        std::shared_ptr<Search> search;
    };

    void work(const std::stop_token& stop);

    const int m_delayMs;

    std::mutex m_mutex; // for all that follows
    QSet<quint64> m_pipesBefore;
    std::condition_variable_any m_hasWork;
    std::condition_variable m_hasResult;
    std::deque<Job> m_jobs;
    std::jthread m_thread; // the last member, so that it ends first
};

} // namespace clip::app
