#include "program_files.hpp"

#include <QFile>
#include <QFileInfo>

#include <ctime>
#include <utility>

#include <fcntl.h>
#include <unistd.h>

namespace clip::app {

namespace {

// Looks that come later than this after the last one do not count what lies between: the computer was asleep.
constexpr int missedLooks = 4;

} // namespace

ProgramFiles::Paths ProgramFiles::installed()
{
    Paths paths;
    paths.program = QFile::symLinkTarget(paths.running);
    // So the system calls a file that was replaced before Clip has come this far.
    if (const QString ending = QStringLiteral(" (deleted)"); paths.program.endsWith(ending) && !QFileInfo::exists(paths.program))
        paths.program.chop(ending.size());
    const QString folder = paths.program.section(u'/', 0, -2);
    paths.recorder = folder + "/clip-recorder";
    const QString entry = folder.section(u'/', 0, -2) + "/share/applications/org.clip.Clip.desktop";
    if (QFileInfo::exists(entry))
        paths.desktopEntry = entry;
    return paths;
}

qint64 ProgramFiles::sinceBoot()
{
    timespec time{};
    ::clock_gettime(CLOCK_BOOTTIME, &time);
    return qint64(time.tv_sec) * 1'000 + time.tv_nsec / 1'000'000;
}

ProgramFiles::ProgramFiles(const Paths& paths, const Times& times, int recorderFile, QObject* parent)
    : QObject(parent), m_paths(paths), m_times(times),
      m_recorderFile(recorderFile >= 0 ? recorderFile : ::open(QFile::encodeName(paths.recorder), O_RDONLY | O_CLOEXEC)),
      m_ownProgram(identity(paths.running))
{
    if (m_recorderFile >= 0)
        m_ownRecorder = identity(QStringLiteral("/proc/self/fd/%1").arg(m_recorderFile));
    look();
    connect(&m_timer, &QTimer::timeout, this, &ProgramFiles::look);
    m_timer.start(m_times.lookMs);
}

ProgramFiles::~ProgramFiles()
{
    if (m_recorderFile >= 0)
        ::close(m_recorderFile);
}

ProgramFiles::Found ProgramFiles::identity(const QString& path)
{
    struct stat info {};
    if (::stat(QFile::encodeName(path).constData(), &info) != 0)
        return std::nullopt;
    return Identity{info.st_dev, info.st_ino, info.st_size, qint64(info.st_ctim.tv_sec) * 1'000'000'000 + info.st_ctim.tv_nsec};
}

QString ProgramFiles::ownRecorder() const
{
    const Found there = identity(m_paths.recorder);
    if (m_recorderFile < 0 || (there && m_ownRecorder && there->isSameFile(*m_ownRecorder)))
        return m_paths.recorder;
    return QStringLiteral("/proc/%1/fd/%2").arg(::getpid()).arg(m_recorderFile);
}

bool ProgramFiles::isForeignRecorder(qint64 pid) const
{
    const QString file = QStringLiteral("/proc/%1/exe").arg(pid);
    if (!QFile::symLinkTarget(file).endsWith(QStringLiteral(" (deleted)")))
        return false;
    const Found running = identity(file);
    return m_ownRecorder ? running && !running->isSameFile(*m_ownRecorder) : !m_now.isReplaced;
}

void ProgramFiles::look()
{
    const qint64 now = m_times.now();
    const Found program = identity(m_paths.program), recorder = identity(m_paths.recorder);
    const bool isAfterBreak = !m_lastLook || now < *m_lastLook || now - *m_lastLook > qint64(missedLooks) * m_times.lookMs;
    m_lastLook = now;
    if (program != m_program || recorder != m_recorder || m_state == 0)
        ++m_state;
    if (isAfterBreak || program != m_program || recorder != m_recorder)
        m_sameSince = now;
    m_program = program;
    m_recorder = recorder;

    if (program || recorder || m_paths.desktopEntry.isEmpty() || QFileInfo::exists(m_paths.desktopEntry))
        m_goneSince.reset();
    else if (!m_goneSince || isAfterBreak)
        m_goneSince = now;

    const auto isOther = [](const Found& own, const Found& there) { return there && !(own && there->isSameFile(*own)); };
    Known known;
    known.isReplaced = isOther(m_ownProgram, program) || isOther(m_ownRecorder, recorder);
    known.isSettled = known.isReplaced && program && recorder && now - m_sameSince >= m_times.settleMs;
    known.isMissing = !program;
    known.isRemoved = m_goneSince && now - *m_goneSince >= m_times.goneMs;
    // Not only at the next look in the interval, which may come a moment too early.
    if (known.isReplaced && !known.isSettled && m_sameSince == now)
        QTimer::singleShot(m_times.settleMs + 50, this, &ProgramFiles::look);
    if (std::exchange(m_now, known) != known)
        emit changed();
}

} // namespace clip::app
