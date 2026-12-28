#pragma once

#include "clip/history_store.hpp"

#include <QDeadlineTimer>
#include <QStringList>

#include <functional>
#include <mutex>
#include <optional>

namespace clip::recorder {

enum class Outcome {
    Complete,
    NoAnswer, // the program did not answer in time
    TooLarge,
    Empty, // it had nothing to give, or has just closed
    Gone // there is another content now
};

// What is known about the program that copied something.
struct FoundProgram {
    std::optional<Program> program; // only if there is no doubt
    QStringList possible; // the ids of all programs that it can have been, without order
};

// Whether it is worth waiting until the desktop has told anything at all, in the first moment after the start.
enum class FirstReport { NotAwaited, Awaited };

struct Change {
    int changes = 1; // since the last report
    bool refill = false; // the desktop put back what a closed program had copied
    bool present = false; // it was there already, and the desktop only tells it anew; no copy
    bool emptied = false; // the program has closed, and nothing is there any more; no copy, and nothing else counts
    std::optional<Program> program = {}; // that copied it
    QStringList possible = {}; // beside `program`, from sources that fill it in themselves
    std::function<FoundProgram(FirstReport)> findProgram = {}; // may wait a moment; empty if `program` says it already
};

struct Offer {
    Outcome outcome = Outcome::Complete;
    QList<QByteArray> names; // in the offered order
};

struct Content {
    Outcome outcome = Outcome::Complete;
    QByteArray data; // only if Complete
    // Another program has copied meanwhile, and the data may be of that one. The change has been reported, or is about to be.
    bool mayBeNext = false;
};

// The clipboard of a desktop. Everything about it is judged by these outcomes, never by times.
class ClipboardSource {
public:
    virtual ~ClipboardSource() = default;

    virtual Offer offer() = 0;
    // May block. Within one call an implementation may be unable to keep the limits; the watchdog keeps them then.
    virtual Content read(const QByteArray& name, qint64 maxBytes, QDeadlineTimer deadline) = 0;

    // Around everything that is done with one content, also what comes after the last call of the above: changes wait
    // all that time.
    virtual void readingBegins() {}
    virtual void readingEnds() {}

    // Returns when every change until now has arrived in this process. What is left of it waits in the event loop.
    virtual void catchUp() {}

    // Whether the desktop tells which program has copied. May be called from any thread.
    virtual bool canName() const { return true; }
    // Called at each change of that, in any thread, until it is replaced.
    void setNamingListener(std::function<void()> listener)
    {
        const std::scoped_lock lock(m_namingMutex);
        m_namingListener = std::move(listener);
    }

    // May also be called while a call of the above is running.
    void setListener(std::function<void(const Change&)> listener) { m_listener = std::move(listener); }

protected:
    void reportChange(const Change& change)
    {
        if (m_listener)
            m_listener(change);
    }

    void reportNaming()
    {
        const std::scoped_lock lock(m_namingMutex);
        if (m_namingListener)
            m_namingListener();
    }

private:
    std::function<void(const Change&)> m_listener;
    std::mutex m_namingMutex;
    std::function<void()> m_namingListener; // under it
};

} // namespace clip::recorder
