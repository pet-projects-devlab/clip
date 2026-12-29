#include "target_pipes.hpp"

#include <QFile>
#include <QHash>
#include <QList>

#include <algorithm>
#include <array>
#include <chrono>
#include <memory>
#include <utility>

#include <dirent.h>
#include <unistd.h>

namespace clip::app {

namespace {

// The entries of a folder whose names are numbers; nothing if it cannot be read.
std::optional<QList<qint64>> numbersIn(const QByteArray& folder)
{
    const std::unique_ptr<DIR, int (*)(DIR*)> open(::opendir(folder.constData()), &::closedir);
    if (!open)
        return std::nullopt;
    QList<qint64> result;
    while (const dirent* entry = ::readdir(open.get())) {
        bool isNumber = false;
        const qint64 number = QByteArray(entry->d_name).toLongLong(&isNumber);
        if (isNumber)
            result << number;
    }
    return result;
}

} // namespace

TargetPipes::TargetPipes(int delayMs, QByteArray proc, int noteDelayMs)
    : m_delayMs(delayMs), m_noteDelayMs(noteDelayMs), m_proc(std::move(proc)), m_thread([this](const std::stop_token& stop) { work(stop); })
{
}

TargetPipes::~TargetPipes()
{
    m_thread.request_stop();
    m_thread.join();
}

void TargetPipes::prepare(qint64 pid)
{
    std::unique_lock lock(m_mutex);
    // One that comes too late would take the pipe of the paste for an old one. On a very busy computer it took up to 208 ms.
    m_isPrepared = finish(pid, 300, lock);
}

TargetPipes::Look TargetPipes::look()
{
    std::unique_lock lock(m_mutex);
    // Usually less than 1 ms, on a very busy computer up to 76.
    return m_isPrepared && finish(std::nullopt, 100, lock) ? m_result : Look::Unreadable;
}

// Gives the thread a job; false if it has not done it in this time.
bool TargetPipes::finish(std::optional<qint64> pid, int limitMs, std::unique_lock<std::mutex>& lock)
{
    const int number = ++m_asked;
    m_job = Job{number, pid};
    m_hasWork.notify_one();
    return m_hasResult.wait_for(lock, std::chrono::milliseconds(limitMs), [&] { return m_done == number; });
}

void TargetPipes::work(const std::stop_token& stop)
{
    std::optional<Noted> before;
    std::unique_lock lock(m_mutex);
    while (m_hasWork.wait(lock, stop, [this] { return m_job.has_value(); })) {
        const Job job = *std::exchange(m_job, std::nullopt);
        if (const int delayMs = job.pid ? m_noteDelayMs : m_delayMs; delayMs > 0)
            m_hasWork.wait_for(lock, stop, std::chrono::milliseconds(delayMs), [] { return false; });
        if (stop.stop_requested())
            return;
        lock.unlock();
        Look result = Look::Unreadable;
        if (job.pid)
            before = noted(*job.pid);
        else if (before)
            result = lookAt(*before);
        lock.lock();
        m_result = result;
        m_done = job.number;
        m_hasResult.notify_all();
    }
}

std::optional<TargetPipes::Process> TargetPipes::processAt(qint64 pid, qint64* parent) const
{
    QFile file(QFile::decodeName(m_proc + '/' + QByteArray::number(pid) + "/stat"));
    if (!file.open(QIODevice::ReadOnly))
        return std::nullopt;
    const QByteArray stat = file.readAll();
    const qsizetype end = stat.lastIndexOf(')'); // the name before it may have spaces and brackets
    const QList<QByteArray> fields = stat.sliced(end + 1).simplified().split(' ');
    if (end < 0 || fields.size() < 20)
        return std::nullopt;
    if (parent)
        *parent = fields[1].toLongLong();
    return Process{pid, fields[19]};
}

// Nothing if they cannot be read, or if the number belongs to another process now.
std::optional<QSet<quint64>> TargetPipes::pipesOf(const Process& process) const
{
    const QByteArray folder = m_proc + '/' + QByteArray::number(process.pid) + "/fd";
    const auto files = numbersIn(folder);
    if (!files)
        return std::nullopt;
    QSet<quint64> result;
    for (const qint64 file : *files) {
        std::array<char, 64> target{};
        const ssize_t size = ::readlink((folder + '/' + QByteArray::number(file)).constData(), target.data(), target.size());
        const QByteArrayView name(target.data(), std::max<ssize_t>(size, 0));
        if (name.startsWith("pipe:[") && name.endsWith(']'))
            result << name.sliced(6, name.size() - 7).toByteArray().toULongLong();
    }
    // Asked last: if it is still the same one, the files were its own.
    const auto now = processAt(process.pid);
    return now && now->started == process.started ? std::optional(result) : std::nullopt;
}

std::optional<TargetPipes::Noted> TargetPipes::noted(qint64 pid) const
{
    const auto target = processAt(pid);
    if (!target)
        return std::nullopt;
    QHash<qint64, QList<Process>> children; // by the number of the parent
    for (const qint64 number : numbersIn(m_proc).value_or(QList<qint64>())) {
        qint64 parent = 0;
        if (const auto process = processAt(number, &parent); process && number != pid)
            children[parent] << *process;
    }
    // Those whose files cannot be read now are left out, or later all their pipes would seem to be new.
    Noted result;
    QList<Process> waiting{*target};
    while (!waiting.isEmpty()) {
        const Process process = waiting.takeFirst();
        const auto pipes = pipesOf(process);
        if (!pipes && process.pid == pid)
            return std::nullopt;
        if (pipes) {
            result.processes.push_back(process);
            result.pipes += *pipes;
        }
        waiting += children.take(process.pid);
    }
    return result;
}

TargetPipes::Look TargetPipes::lookAt(const Noted& before) const
{
    Look result = Look::None;
    for (const Process& process : before.processes) {
        const auto pipes = pipesOf(process);
        if (pipes && !before.pipes.contains(*pipes))
            return Look::New;
        if (!pipes && process.pid == before.processes.front().pid)
            result = Look::Unreadable;
    }
    return result;
}

} // namespace clip::app
