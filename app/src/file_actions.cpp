#include "file_actions.hpp"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDesktopServices>
#include <QStandardPaths>
#include <QUrl>

#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace clip::app {

namespace {

QByteArray extensionOf(const QByteArray& path)
{
    const QByteArray name = path.sliced(path.lastIndexOf('/') + 1);
    const qsizetype dot = name.lastIndexOf('.');
    return dot < 0 ? QByteArray() : name.sliced(dot + 1).toLower();
}

bool isProgramName(const QByteArray& path)
{
    static const QSet<QByteArray> extensions{"desktop", "directory", "kdelnk", "exe", "com", "scr", "pif", "bat", "cmd", "msi", "msp",
                                             "lnk", "ps1", "vbs", "vbe", "wsf", "hta", "reg", "jar", "jnlp", "appimage", "run"};
    return extensions.contains(extensionOf(path));
}

bool isScriptName(const QByteArray& path)
{
    static const QSet<QByteArray> extensions{"sh", "bash", "zsh", "ksh", "csh", "fish", "py", "pl", "rb", "tcl"};
    return extensions.contains(extensionOf(path));
}

bool isDesktopEntry(const QByteArray& beginning)
{
    for (const QByteArray& line : beginning.split('\n')) {
        const QByteArray words = line.trimmed();
        if (!words.isEmpty() && !words.startsWith('#'))
            return words == "[Desktop Entry]";
    }
    return false;
}

// The first 4 KB of exactly this file. Does not wait for the other end of a pipe or a device.
std::optional<QByteArray> beginningOf(const QByteArray& path, const struct stat& expected)
{
    const int file = ::open(path.constData(), O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
    if (file < 0)
        return {};
    const auto close = qScopeGuard([file] { ::close(file); });
    struct stat opened {};
    if (::fstat(file, &opened) != 0 || opened.st_dev != expected.st_dev || opened.st_ino != expected.st_ino)
        return {};
    QByteArray data(4'096, Qt::Uninitialized);
    qsizetype size = 0;
    while (size < data.size()) {
        const ssize_t count = ::read(file, data.data() + size, static_cast<std::size_t>(data.size() - size));
        if (count < 0 && errno == EINTR)
            continue;
        if (count < 0)
            return {};
        if (count == 0)
            break;
        size += count;
    }
    data.truncate(size);
    return data;
}

} // namespace

Examined examineFile(const QByteArray& path)
{
    using Answer = Examined::Answer;
    const std::unique_ptr<char, decltype(&std::free)> resolved(::realpath(path.constData(), nullptr), &std::free);
    struct stat info {};
    if (!resolved || ::stat(resolved.get(), &info) != 0)
        return {errno == ENOENT || errno == ENOTDIR ? Answer::NotFound : Answer::UnknownType, false, {}};
    const QByteArray target = resolved.get();
    if (S_ISDIR(info.st_mode))
        return {Answer::Allowed, true, target};
    if (!S_ISREG(info.st_mode))
        return {Answer::UnknownType, false, target};
    if (isProgramName(path) || isProgramName(target))
        return {Answer::Program, false, target};
    const std::optional<QByteArray> beginning = beginningOf(target, info);
    if (!beginning)
        return {Answer::UnknownType, false, target};
    const bool isScript = beginning->startsWith("#!") || isScriptName(path) || isScriptName(target);
    const bool isProgram = beginning->startsWith("\x7f" "ELF") || beginning->startsWith("MZ") || isDesktopEntry(*beginning)
        || (isScript && (info.st_mode & (S_IXUSR | S_IXGRP | S_IXOTH)) != 0);
    return {isProgram ? Answer::Program : Answer::Allowed, false, target};
}

FileActions::FileActions(FileChecker& checker, Examine examine, int fileManagerMs)
    : m_checker(checker), m_examine(std::move(examine)), m_fileManagerMs(fileManagerMs)
{
}

void FileActions::begin(Callback done)
{
    m_busy = std::make_unique<QObject>();
    m_done = std::move(done);
}

void FileActions::end(Outcome outcome)
{
    if (m_busy) {
        m_checker.cancelAll(m_busy.get());
        m_busy.release()->deleteLater(); // it may be what has called
    }
    if (const Callback done = std::exchange(m_done, {}))
        done(outcome);
}

void FileActions::cancel()
{
    m_done = {};
    end(Outcome::Done);
}

FileActions::Outcome FileActions::openPath(const QByteArray& path)
{
    if (QStandardPaths::findExecutable(QStringLiteral("xdg-open")).isEmpty())
        return Outcome::NoXdgOpen; // Qt would take a browser instead
    const bool isOpened = QDesktopServices::openUrl(QUrl::fromEncoded("file://" + path.toPercentEncoding("/")));
    return isOpened ? Outcome::Done : Outcome::NoXdgOpen;
}

void FileActions::open(const FileDetails& file, Callback done)
{
    if (isBusy())
        return;
    begin(std::move(done));
    const std::optional<QByteArray> path = FileChecker::localPath(file.uri);
    if (!path) {
        end(Outcome::Elsewhere);
        return;
    }
    m_checker.examine<Examined>(*path, [examine = m_examine, path = *path] { return examine(path); }, m_busy.get(),
                                [this, busy = m_busy.get()](const std::optional<Examined>& examined) {
        if (m_busy.get() != busy)
            return; // cancelled while the answer was on its way
        if (!examined) {
            end(Outcome::NoAnswer);
            return;
        }
        switch (examined->answer) {
        case Examined::Answer::Allowed: end(openPath(examined->path)); break;
        case Examined::Answer::Program: end(Outcome::Program); break;
        case Examined::Answer::UnknownType: end(Outcome::UnknownType); break;
        case Examined::Answer::NotFound: end(Outcome::FileNotFound); break;
        }
    });
}

void FileActions::show(const FileDetails& file, Callback done)
{
    if (isBusy())
        return;
    begin(std::move(done));
    const std::optional<QByteArray> path = FileChecker::localPath(file.uri);
    const auto giveUp = [this] { end(Outcome::NoFileManager); };
    if (!path) {
        showInFileManager(file.uri, giveUp);
        return;
    }
    m_checker.check({file}, FileChecker::Priority::Action, m_busy.get(), [this, giveUp, path = *path](const QList<FileNow>& now) {
        m_checker.cancelAll(m_busy.get()); // only the first answer counts
        const QByteArray folder = path.first(std::max<qsizetype>(path.lastIndexOf('/', path.endsWith('/') ? -2 : -1), 1));
        const QByteArray address = "file://" + path.toPercentEncoding("/");
        if (now[0].state == FileState::NotFound)
            openFolder(folder);
        else if (now[0].state == FileState::NotChecked)
            showInFileManager(address, giveUp); // opening the folder would mean looking it up
        else
            showInFileManager(address, [this, folder] { openFolder(folder); });
    });
}

// Without an answer in time nothing else is tried, because the window may still come.
void FileActions::showInFileManager(const QByteArray& address, std::function<void()> otherwise)
{
    QDBusMessage call = QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.FileManager1"), QStringLiteral("/org/freedesktop/FileManager1"),
                                                       QStringLiteral("org.freedesktop.FileManager1"), QStringLiteral("ShowItems"));
    call.setArguments({QStringList{QString::fromLatin1(address)}, QString()});
    auto* watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(call, m_fileManagerMs), m_busy.get());
    connect(watcher, &QDBusPendingCallWatcher::finished, m_busy.get(), [this, watcher, busy = m_busy.get(), otherwise = std::move(otherwise)] {
        if (m_busy.get() != busy)
            return;
        const QDBusPendingReply<> reply = *watcher;
        if (!reply.isError())
            end(Outcome::Done);
        else if (const auto type = reply.error().type(); type == QDBusError::NoReply || type == QDBusError::Timeout || type == QDBusError::TimedOut)
            end(Outcome::NoFileManager);
        else
            otherwise();
    });
}

void FileActions::openFolder(const QByteArray& path)
{
    m_checker.examine<Examined>(path, [examine = m_examine, path] { return examine(path); }, m_busy.get(),
                                [this, busy = m_busy.get()](const std::optional<Examined>& examined) {
        if (m_busy.get() != busy)
            return;
        if (!examined)
            end(Outcome::NoAnswer);
        else if (examined->answer != Examined::Answer::Allowed || !examined->isFolder)
            end(Outcome::FolderNotFound);
        else
            end(openPath(examined->path));
    });
}

} // namespace clip::app
