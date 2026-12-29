#include "process.hpp"
#include "handover.hpp"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QList>
#include <QStandardPaths>

#include <algorithm>

#include <cerrno>
#include <csignal>
#include <cstdio>

#include <fcntl.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <unistd.h>

namespace clip::handover {

int timeFor([[maybe_unused]] const char* name, int normal)
{
#ifdef CLIP_TEST_TIMES
    for (const QByteArray& setting : qgetenv("CLIP_TEST_TIMES").split(',')) {
        if (setting.startsWith(QByteArray(name) + '='))
            return setting.mid(setting.indexOf('=') + 1).toInt();
    }
#endif
    return normal;
}

void noteRequest([[maybe_unused]] const QByteArray& name)
{
#ifdef CLIP_TEST_TIMES
    if (qEnvironmentVariableIsEmpty("CLIP_TEST_REQUESTS"))
        return;
    QFile file(QFile::decodeName(qgetenv("CLIP_TEST_REQUESTS")));
    if (file.open(QIODevice::Append))
        file.write(name + '\n');
#endif
}

void noteKeptOut(const QByteArray& login, bool on)
{
    QFile note(QFileInfo(socketPath()).path() + u'/' + QLatin1StringView(keptOutNote));
    if (on ? !note.open(QIODevice::WriteOnly) || note.write(login) < 0 : note.exists() && !note.remove())
        std::fputs("clip-recorder: a note could not be changed\n", stderr);
}

void forbidRefills()
{
    QFile note(QFileInfo(socketPath()).path() + u'/' + QLatin1StringView(refillNote));
    if (!note.exists() || note.remove())
        return;
    if (!note.open(QIODevice::WriteOnly) || note.write("no") < 0) // which is no login
        std::fputs("clip-recorder: a note could not be removed\n", stderr);
}

void switchOffCrashDumps()
{
    rlimit cores{};
    ::getrlimit(RLIMIT_CORE, &cores);
    cores.rlim_max = std::min<rlim_t>(cores.rlim_max, 1);
    cores.rlim_cur = cores.rlim_max;
    ::setrlimit(RLIMIT_CORE, &cores);
}

namespace {

QString sessionFolder()
{
    return QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + QStringLiteral("/clip");
}

} // namespace

QString freePrivateAddress(const QString& socketName)
{
    const QString socket = sessionFolder() + u'/' + socketName;
    QDir().mkpath(sessionFolder());
    QFile::setPermissions(sessionFolder(), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    QFile::remove(socket);
    // In addresses of D-Bus only these may stand for themselves.
    return QStringLiteral("unix:path=") + QString::fromLatin1(QFile::encodeName(socket).toPercentEncoding("/\\*", "~"));
}

void removePrivateSocket(const QString& socketName)
{
    QFile::remove(sessionFolder() + u'/' + socketName);
}

void setProcessName(const char* name) { ::prctl(PR_SET_NAME, name); }

QString programFolder() { return QFile::symLinkTarget(QStringLiteral("/proc/self/exe")).section(u'/', 0, -2); }

bool RestartLimit::allows()
{
    while (!m_recent.empty() && m_recent.front().hasExpired())
        m_recent.pop_front();
    if (m_recent.size() >= 3)
        return false;
    m_recent.emplace_back(5 * 60'000);
    return true;
}

namespace {

int signalPipe[2] = {-1, -1};

void passOn(int)
{
    const int before = errno;
    // Nothing can be done here if it fails; the pipe is full only if the request has long been passed on.
    [[maybe_unused]] const auto written = ::write(signalPipe[1], "x", 1);
    errno = before;
}

int openedSignalPipe()
{
    if (::pipe2(signalPipe, O_CLOEXEC | O_NONBLOCK) != 0)
        qFatal("no pipe for signals");
    return signalPipe[0];
}

void setHandler(void (*handler)(int))
{
    struct sigaction action {};
    action.sa_handler = handler;
    action.sa_flags = SA_RESTART;
    for (const int signal : {SIGTERM, SIGINT, SIGHUP})
        ::sigaction(signal, &action, nullptr);
}

} // namespace

TerminationRequest::TerminationRequest() : m_notifier(openedSignalPipe(), QSocketNotifier::Read)
{
    connect(&m_notifier, &QSocketNotifier::activated, this, [this] {
        char byte = 0;
        while (::read(signalPipe[0], &byte, 1) == 1) {}
        emit received();
    });
    setHandler(&passOn);
}

TerminationRequest::~TerminationRequest()
{
    setHandler(SIG_DFL);
    ::close(signalPipe[0]);
    ::close(signalPipe[1]);
}

} // namespace clip::handover
