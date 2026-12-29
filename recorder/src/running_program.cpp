#include "running_program.hpp"

#include <QByteArray>
#include <QFile>

#include <array>

#include <cerrno>
#include <climits>

#include <fcntl.h>
#include <unistd.h>

namespace clip::recorder {

namespace {

constexpr int longestStart = 4'096; // of a command line, up to the end of the program file

QString nameIn(const QByteArray& path)
{
    return QFile::decodeName(path.sliced(path.lastIndexOf('/') + 1));
}

// The next argument, read letter by letter so that nothing behind it gets into the memory. False at the end.
bool readArgument(int file, int& left, QByteArray& argument)
{
    argument.clear();
    while (left > 0) {
        char letter = 0;
        const ssize_t count = ::read(file, &letter, 1);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            return false;
        --left;
        if (letter == '\0')
            return true;
        argument += letter;
    }
    return false;
}

} // namespace

QString fileRunByMono(int commandLine)
{
    int left = longestStart;
    QByteArray argument;
    if (!readArgument(commandLine, left, argument)) // Mono itself
        return {};
    while (readArgument(commandLine, left, argument)) {
        if (argument.startsWith('-')) {
            if (argument == "--config" && !readArgument(commandLine, left, argument))
                return {};
            continue;
        }
        QString name = nameIn(argument);
        if (name.endsWith(u".exe", Qt::CaseInsensitive))
            name.chop(4);
        return name;
    }
    return {};
}

RunningProgram runningProgram(qint64 pid)
{
    if (pid <= 0)
        return {};
    // Over the folder both files belong to the same process, also if its number is used again meanwhile.
    const int folder = ::open(("/proc/" + QByteArray::number(pid)).constData(), O_PATH | O_DIRECTORY | O_CLOEXEC);
    if (folder < 0)
        return {};
    RunningProgram program;
    std::array<char, PATH_MAX> path;
    if (const ssize_t size = ::readlinkat(folder, "exe", path.data(), path.size()); size > 0) {
        QByteArray file(path.data(), size);
        if (constexpr QByteArrayView deleted = " (deleted)"; file.endsWith(deleted)) // as after an update
            file.chop(deleted.size());
        program.name = nameIn(file);
    }
    if (program.name == u"mono" || program.name.startsWith(u"mono-")) {
        program = {};
        if (const int commandLine = ::openat(folder, "cmdline", O_RDONLY | O_CLOEXEC); commandLine >= 0) {
            program.name = fileRunByMono(commandLine);
            program.isRunByMono = !program.name.isEmpty();
            ::close(commandLine);
        }
    }
    ::close(folder);
    return program;
}

} // namespace clip::recorder
