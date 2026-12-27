#include "file_checker.hpp"

#include <QDir>
#include <QFile>
#include <QSysInfo>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <sys/stat.h>
#include <system_error>
#include <thread>
#include <vector>

namespace clip::app {

namespace {

constexpr std::size_t mostThreads = 4;
constexpr int moreMs = 50; // so that many late answers are delivered together

bool isBelow(const QByteArray& path, const QByteArray& folder)
{
    return folder == "/" || path == folder || (path.startsWith(folder) && path[folder.size()] == '/');
}

// Without `..`, which would hide the drive. Every byte stays what it is.
QByteArray cleaned(const QByteArray& path)
{
    return QDir::cleanPath(QString::fromLatin1(path)).toLatin1();
}

} // namespace

FileFacts statFile(const QByteArray& path)
{
    struct stat info {};
    if (::stat(path.constData(), &info) != 0)
        return {errno == ENOENT || errno == ENOTDIR ? FileFacts::Found::No : FileFacts::Found::Unknown};
    return {FileFacts::Found::Yes, S_ISDIR(info.st_mode), info.st_size, info.st_mtim.tv_sec * 1'000 + info.st_mtim.tv_nsec / 1'000'000};
}

QList<Drive> parseDrives(const QByteArray& mountInfo)
{
    static const QList<QByteArray> networks{"nfs", "nfs4", "cifs", "smb3", "afs", "ceph", "9p", "autofs", "davfs"};
    QList<Drive> drives;
    for (const QByteArray& line : mountInfo.split('\n')) {
        const qsizetype middle = line.indexOf(" - ");
        const QByteArray escaped = line.split(' ').value(4);
        if (middle < 0 || escaped.isEmpty())
            continue;
        QByteArray folder;
        for (qsizetype i = 0; i < escaped.size(); ++i) {
            bool isNumber = false;
            const int code = escaped[i] == '\\' ? escaped.mid(i + 1, 3).toInt(&isNumber, 8) : 0;
            folder += isNumber ? static_cast<char>(code) : escaped[i];
            i += isNumber ? 3 : 0;
        }
        const QByteArray type = line.sliced(middle + 3).split(' ').constFirst();
        // fuseblk is a drive of this computer with another system's files.
        drives << Drive{folder, networks.contains(type) || (type.startsWith("fuse") && type != "fuseblk")};
    }
    return drives;
}

QList<Drive> readDrives()
{
    QFile file(QStringLiteral("/proc/self/mountinfo"));
    return file.open(QIODevice::ReadOnly) ? parseDrives(file.readAll()) : QList<Drive>();
}

FileNow compare(const FileDetails& atCopyTime, const FileFacts& now)
{
    if (now.found == FileFacts::Found::Unknown)
        return {FileState::NotChecked, false, {}, {}};
    if (now.found == FileFacts::Found::No)
        return {FileState::NotFound, false, {}, {}};
    FileNow result{FileState::InPlace, now.isFolder, now.size, now.modifiedMs};
    if (atCopyTime.isFolder.value_or(now.isFolder) != now.isFolder)
        result.state = FileState::Changed;
    else if (now.isFolder)
        return result;
    else if (atCopyTime.size.value_or(now.size) != now.size || atCopyTime.modifiedMs.value_or(now.modifiedMs) != now.modifiedMs)
        result.state = FileState::Changed;
    else if (atCopyTime.size || atCopyTime.modifiedMs)
        result.state = FileState::Unchanged;
    return result;
}

// What the threads share. It lives as long as the last of them, which may be longer than the checker.
struct FileChecker::Threads {
    using Clock = std::chrono::steady_clock;
    struct Job {
        quint64 number = 0;
        Priority priority = Priority::Rows;
        QByteArray place;
        std::function<std::function<void()>()> run; // gives what has to be done in the checker's thread
        QByteArray path = {}; // of a file that is looked up
    };

    std::mutex mutex;
    std::condition_variable wake;
    std::vector<Job> jobs;
    std::map<QByteArray, Clock::time_point> asked; // places, and since when
    std::size_t threads = 0;
    std::size_t idle = 0;
    quint64 lastNumber = 0;
    QObject* checker = nullptr; // null when it is gone

    // The next job whose place is not being asked.
    std::vector<Job>::iterator next()
    {
        auto best = jobs.end();
        for (auto job = jobs.begin(); job != jobs.end(); ++job) {
            if (!asked.contains(job->place)
                && (best == jobs.end() || std::pair(job->priority, job->number) < std::pair(best->priority, best->number)))
                best = job;
        }
        return best;
    }

    static void work(const std::shared_ptr<Threads>& shared)
    {
        std::unique_lock lock(shared->mutex);
        while (true) {
            ++shared->idle;
            shared->wake.wait(lock, [&] { return !shared->checker || shared->next() != shared->jobs.end(); });
            --shared->idle;
            if (!shared->checker)
                return;
            const auto next = shared->next();
            const Job job = std::move(*next);
            shared->jobs.erase(next);
            shared->asked[job.place] = Clock::now();
            lock.unlock();
            std::function<void()> then = job.run();
            lock.lock();
            shared->asked.erase(job.place);
            if (shared->checker)
                QMetaObject::invokeMethod(shared->checker, std::move(then), Qt::QueuedConnection);
            shared->wake.notify_all(); // others may have waited for this place
        }
    }

    static quint64 add(const std::shared_ptr<Threads>& shared, Job job)
    {
        const std::scoped_lock lock(shared->mutex);
        job.number = ++shared->lastNumber;
        shared->jobs.push_back(std::move(job));
        if (shared->threads < mostThreads && shared->idle < shared->jobs.size()) {
            try {
                std::thread([shared] { work(shared); }).detach();
                ++shared->threads;
            } catch (const std::system_error&) {
                // Then the others do it, or nobody, and the files count as not checked.
            }
        }
        shared->wake.notify_all();
        return shared->lastNumber;
    }

    void drop(quint64 number)
    {
        const std::scoped_lock lock(mutex);
        std::erase_if(jobs, [&](const Job& job) { return job.number == number; });
    }

    void hurry(quint64 number, Priority priority)
    {
        const std::scoped_lock lock(mutex);
        for (Job& job : jobs) {
            if (job.number == number)
                job.priority = std::min(job.priority, priority);
        }
    }

    bool isSilent(const QByteArray& place, int slowMs)
    {
        const std::scoped_lock lock(mutex);
        const auto since = asked.find(place);
        return since != asked.end() && Clock::now() - since->second >= std::chrono::milliseconds(slowMs);
    }
};

FileChecker::FileChecker(LookUp lookUp, Drives drives, int slowMs)
    : m_lookUp(std::move(lookUp)), m_readDrives(std::move(drives)), m_slowMs(slowMs), m_threads(std::make_shared<Threads>())
{
    m_threads->checker = this;
}

FileChecker::~FileChecker()
{
    {
        const std::scoped_lock lock(m_threads->mutex);
        m_threads->checker = nullptr;
        m_threads->jobs.clear();
    }
    m_threads->wake.notify_all();
}

std::optional<QByteArray> FileChecker::localPath(const QByteArray& uri)
{
    if (uri.left(5).compare("file:", Qt::CaseInsensitive) != 0)
        return {};
    QByteArray path = uri.sliced(5);
    if (path.startsWith("//")) {
        const qsizetype slash = path.indexOf('/', 2);
        const QByteArray host = slash < 0 ? QByteArray() : path.sliced(2, slash - 2);
        if (slash < 0
            || (!host.isEmpty() && host.compare("localhost", Qt::CaseInsensitive) != 0
                && host.compare(QSysInfo::machineHostName().toUtf8(), Qt::CaseInsensitive) != 0))
            return {};
        path = path.sliced(slash);
    }
    path = QByteArray::fromPercentEncoding(path);
    if (!path.startsWith('/') || path.contains('\0'))
        return {};
    return path;
}

const Drive* FileChecker::driveOf(const QByteArray& path) const
{
    if (!m_drivesAge.isValid() || m_drivesAge.elapsed() > 5'000) {
        m_drives = m_readDrives();
        m_drivesAge.start();
    }
    const QByteArray clean = cleaned(path);
    const Drive* found = nullptr;
    for (const Drive& drive : m_drives) { // of two at the same place the later one hides the other
        if (isBelow(clean, drive.folder) && (!found || drive.folder.size() >= found->folder.size()))
            found = &drive;
    }
    return found;
}

bool FileChecker::isOnNetwork(const QByteArray& uri) const
{
    const std::optional<QByteArray> path = localPath(uri);
    const Drive* drive = path ? driveOf(*path) : nullptr;
    return drive && drive->isNetwork;
}

QByteArray FileChecker::placeOf(const QByteArray& path) const
{
    if (const Drive* drive = driveOf(path); drive && drive->isNetwork)
        return "drive " + drive->folder;
    const QByteArray clean = cleaned(path);
    return clean.first(clean.lastIndexOf('/') + 1);
}

bool FileChecker::Request::isDone() const
{
    return std::ranges::all_of(paths, &QByteArray::isEmpty);
}

bool FileChecker::isStuck(const Request& request) const
{
    for (qsizetype i = 0; i < request.paths.size(); ++i) {
        if (!request.paths[i].isEmpty() && !m_threads->isSilent(request.places[i], m_slowMs))
            return false;
    }
    return true;
}

void FileChecker::check(const QList<FileDetails>& files, Priority priority, QObject* context, Callback callback)
{
    Request request;
    request.asker = context;
    request.context = context;
    request.callback = std::move(callback);
    request.files = files;
    for (const FileDetails& file : files) {
        const std::optional<QByteArray> path = localPath(file.uri);
        request.paths << path.value_or(QByteArray());
        request.places << (path ? placeOf(*path) : QByteArray());
        request.now << FileNow{path ? FileState::Unknown : FileState::NotChecked, false, {}, {}};
        if (!path)
            continue;
        if (const auto asked = m_asked.constFind(*path); asked != m_asked.cend()) {
            m_threads->hurry(*asked, priority);
            continue; // one answer is enough for all
        }
        m_asked[*path] = Threads::add(m_threads, {0, priority, request.places.last(), [this, look = m_lookUp, path = *path] {
            return [this, path, facts = look(path)] { arrived(path, facts); };
        }, *path});
    }
    static quint64 lastNumber = 0;
    const quint64 number = ++lastNumber;
    request.timer = std::make_unique<QTimer>(this); // which deletes it if deleteLater() comes too late
    request.timer->setSingleShot(true);
    request.timer->setTimerType(Qt::PreciseTimer);
    connect(request.timer.get(), &QTimer::timeout, this, [this, number] { deliver(number); });
    request.timer->start(request.isDone() || isStuck(request) ? 0 : m_slowMs);
    m_requests.emplace(number, std::move(request));
}

void FileChecker::arrived(const QByteArray& path, const FileFacts& facts)
{
    m_asked.remove(path);
    QList<quint64> done;
    for (auto& [number, request] : m_requests) {
        bool isNew = false;
        for (qsizetype i = 0; i < request.paths.size(); ++i) {
            if (request.paths[i] == path) {
                request.paths[i].clear();
                request.now[i] = compare(request.files[i], facts);
                isNew = true;
            }
        }
        if (!isNew)
            continue;
        if (request.isDone())
            done << number;
        else if (request.isLate)
            request.timer->start(moreMs);
        else if (isStuck(request))
            request.timer->start(0);
    }
    for (const quint64 number : done)
        deliver(number);
}

void FileChecker::deliver(quint64 number)
{
    const auto found = m_requests.find(number);
    if (found == m_requests.end())
        return; // cancelled by another callback
    Request& request = found->second;
    request.isLate = true;
    QList<FileNow> now = request.now;
    for (FileNow& file : now) {
        if (file.state == FileState::Unknown)
            file.state = FileState::NotChecked;
    }
    const Callback callback = request.callback;
    const QPointer<QObject> context = request.context;
    if (request.isDone()) {
        request.timer.release()->deleteLater(); // it may be the one that calls
        m_requests.erase(found);
    }
    if (context)
        callback(now);
}

void FileChecker::cancelAll(const QObject* context)
{
    std::erase_if(m_requests, [&](auto& request) {
        if (request.second.asker != context)
            return false;
        request.second.timer.release()->deleteLater();
        return true;
    });
    // What nobody waits for any more is not looked up; a running call goes on and is still remembered.
    QSet<QByteArray> wanted;
    for (const auto& [number, request] : m_requests)
        wanted.unite(QSet(request.paths.begin(), request.paths.end()));
    const std::scoped_lock lock(m_threads->mutex);
    std::erase_if(m_threads->jobs, [&](const Threads::Job& job) {
        if (job.path.isEmpty() || wanted.contains(job.path))
            return false;
        m_asked.remove(job.path);
        return true;
    });
}

void FileChecker::examineAny(const QByteArray& path, std::function<std::any()> work, QObject* context,
                             std::function<void(const std::any&)> callback)
{
    const QByteArray place = placeOf(path);
    const bool isSilent = m_threads->isSilent(place, m_slowMs);
    const auto isWanted = std::make_shared<bool>(true);
    auto* timer = new QTimer(this);
    timer->setSingleShot(true);
    const auto answer = [context = QPointer(context), callback = std::move(callback)](const std::any& result) {
        if (context)
            callback(result);
    };
    quint64 number = 0;
    if (!isSilent) {
        number = Threads::add(m_threads, {0, Priority::Action, place, [work = std::move(work), timer, isWanted, answer] {
            return [result = work(), timer, isWanted, answer] {
                if (!std::exchange(*isWanted, false))
                    return; // too late
                delete timer;
                answer(result);
            };
        }});
    }
    connect(timer, &QTimer::timeout, this, [this, timer, number, isWanted, answer] {
        *isWanted = false;
        m_threads->drop(number);
        timer->deleteLater();
        answer({});
    });
    timer->start(isSilent ? 0 : m_slowMs);
}

} // namespace clip::app
