#include "reader_lookup.hpp"

#include <QByteArray>
#include <QFile>
#include <QHash>
#include <QList>

#include <algorithm>
#include <array>
#include <chrono>
#include <memory>

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace clip::app {

namespace {

using namespace std::chrono_literals;

QByteArray contentOf(const QByteArray& path)
{
    QFile file(QString::fromLatin1(path));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// The entries of a folder below /proc whose names are numbers.
QList<qint64> numbersIn(const QByteArray& folder)
{
    QList<qint64> result;
    const std::unique_ptr<DIR, int (*)(DIR*)> open(::opendir(folder.constData()), &::closedir);
    while (const dirent* entry = open ? ::readdir(open.get()) : nullptr) {
        bool isNumber = false;
        const qint64 number = QByteArray(entry->d_name).toLongLong(&isNumber);
        if (isNumber)
            result << number;
    }
    return result;
}

// The number of the pipe behind an open file, 0 if it is something else.
quint64 pipeOf(const QByteArray& process, qint64 file)
{
    std::array<char, 64> target{};
    const ssize_t size = ::readlink((process + "/fd/" + QByteArray::number(file)).constData(), target.data(), target.size());
    const QByteArrayView name(target.data(), std::max<ssize_t>(size, 0));
    if (!name.startsWith("pipe:[") || !name.endsWith(']'))
        return 0;
    return name.sliced(6, name.size() - 7).toByteArray().toULongLong();
}

// Whether the file is open for this: O_RDONLY or O_WRONLY.
bool isOpenFor(int mode, const QByteArray& process, qint64 file)
{
    const QByteArray info = contentOf(process + "/fdinfo/" + QByteArray::number(file));
    const qsizetype start = info.indexOf("flags:");
    if (start < 0)
        return false;
    const qsizetype end = info.indexOf('\n', start);
    const int flags = info.sliced(start + 6, (end < 0 ? info.size() : end) - start - 6).trimmed().toInt(nullptr, 8);
    return (flags & O_ACCMODE) == mode;
}

// Those that lead to another process. A library may have one with both ends here, to wake up its own thread.
QSet<quint64> ownWritingPipes()
{
    QSet<quint64> result, read;
    for (const qint64 file : numbersIn("/proc/self/fd")) {
        if (const quint64 pipe = pipeOf("/proc/self", file); pipe != 0)
            (isOpenFor(O_WRONLY, "/proc/self", file) ? result : read) << pipe;
    }
    return result - read;
}

bool reads(qint64 pid, quint64 pipe)
{
    const QByteArray process = "/proc/" + QByteArray::number(pid);
    return std::ranges::any_of(numbersIn(process + "/fd"), [&](qint64 file) {
        return pipeOf(process, file) == pipe && isOpenFor(O_RDONLY, process, file); // others may hold the other end
    });
}

struct Process {
    qint64 pid = 0;
    qint64 parent = 0;
    QByteArray name; // at most 15 letters
};

std::optional<Process> processOf(qint64 pid)
{
    const QByteArray stat = contentOf("/proc/" + QByteArray::number(pid) + "/stat");
    const qsizetype start = stat.indexOf('('), end = stat.lastIndexOf(')'); // the name may have brackets, too
    if (start < 0 || end < start)
        return std::nullopt;
    return Process{pid, stat.sliced(end + 1).simplified().split(' ').value(1).toLongLong(), stat.sliced(start + 1, end - start - 1)};
}

bool isKWin(const Process& process) { return process.name.startsWith("kwin_wayland"); }

} // namespace

bool isAtOrBelow(qint64 pid, qint64 ancestor)
{
    for (int depth = 0; ancestor > 0 && pid > 1 && depth < 50; ++depth) {
        if (pid == ancestor)
            return true;
        const auto process = processOf(pid);
        pid = process ? process->parent : 0;
    }
    return false;
}

namespace {

// The other processes of the user, the likely readers first.
QList<qint64> inOrder(qint64 target)
{
    QHash<qint64, Process> all;
    for (const qint64 pid : numbersIn("/proc")) {
        struct stat info {};
        if (pid == ::getpid() || ::stat(("/proc/" + QByteArray::number(pid)).constData(), &info) != 0 || info.st_uid != ::getuid())
            continue;
        if (const auto process = processOf(pid))
            all.insert(pid, *process);
    }
    const auto rank = [&](qint64 pid) {
        if (pid == target)
            return 0;
        for (qint64 above = all.value(pid).parent, depth = 0; above > 1 && depth < 50; above = all.value(above).parent, ++depth) {
            if (above == target)
                return 1;
        }
        return isKWin(all.value(pid)) ? 2 : all.value(pid).name == "plasmashell" ? 3 : 4;
    };
    QList<std::pair<int, qint64>> ranked;
    for (auto one = all.keyBegin(); one != all.keyEnd(); ++one)
        ranked.emplace_back(rank(*one), *one);
    std::ranges::sort(ranked);
    QList<qint64> result;
    for (const auto& [place, pid] : ranked)
        result << pid;
    return result;
}

Reader readerOf(quint64 pipe, qint64 target, const QList<qint64>& order, const std::stop_token& stop)
{
    for (const qint64 pid : order) {
        if (stop.stop_requested())
            break;
        if (!reads(pid, pipe))
            continue;
        if (isAtOrBelow(pid, target))
            return {Reader::Kind::Target, pid};
        const auto process = processOf(pid);
        return {process && isKWin(*process) ? Reader::Kind::KWin : Reader::Kind::Other, pid};
    }
    return {};
}

} // namespace

ReaderLookup::ReaderLookup(int delayMs, QObject* parent)
    : QObject(parent), m_delayMs(delayMs), m_thread([this](const std::stop_token& stop) { work(stop); })
{
}

ReaderLookup::~ReaderLookup()
{
    m_thread.request_stop();
    m_thread.join();
}

void ReaderLookup::prepare(qint64 target)
{
    QSet<quint64> pipes = ownWritingPipes();
    {
        const std::lock_guard lock(m_mutex);
        m_pipesBefore = std::move(pipes);
    }
    setTarget(target);
}

void ReaderLookup::setTarget(qint64 target)
{
    {
        const std::lock_guard lock(m_mutex);
        m_jobs.push_back({.newTarget = target, .pipe = 0, .search = {}});
    }
    m_hasWork.notify_one();
}

void ReaderLookup::find(Answer answer)
{
    QSet<quint64> pipes = ownWritingPipes();
    std::optional<Reader> result;
    {
        std::unique_lock lock(m_mutex);
        pipes -= m_pipesBefore;
        if (pipes.size() == 1) {
            const auto search = std::make_shared<Search>();
            search->answer = answer;
            m_jobs.push_back({.newTarget = {}, .pipe = *pipes.begin(), .search = search});
            m_hasWork.notify_one();
            m_hasResult.wait_for(lock, 2ms, [&] { return search->result.has_value(); });
            search->isWaitedFor = false; // from now on the answer comes as an event
            if (!search->result)
                return;
            result = search->result;
        }
    }
    answer(result.value_or(Reader{}));
}

void ReaderLookup::work(const std::stop_token& stop)
{
    qint64 target = 0;
    QList<qint64> order;
    std::unique_lock lock(m_mutex);
    while (m_hasWork.wait(lock, stop, [this] { return !m_jobs.empty(); })) {
        const Job job = std::move(m_jobs.front());
        m_jobs.pop_front();
        if (!job.newTarget && m_delayMs > 0)
            m_hasWork.wait_for(lock, stop, std::chrono::milliseconds(m_delayMs), [] { return false; });
        if (stop.stop_requested())
            return;
        lock.unlock();
        Reader reader;
        if (job.newTarget) {
            target = *job.newTarget;
            order = inOrder(target);
        } else {
            reader = readerOf(job.pipe, target, order, stop);
            if (reader.kind == Reader::Kind::NotFound) // perhaps a new process
                reader = readerOf(job.pipe, target, inOrder(target), stop);
        }
        lock.lock();
        if (job.newTarget)
            continue;
        if (job.search->isWaitedFor) {
            job.search->result = reader;
            m_hasResult.notify_all();
        } else {
            QMetaObject::invokeMethod(this, [answer = job.search->answer, reader] { answer(reader); }, Qt::QueuedConnection);
        }
    }
}

} // namespace clip::app
