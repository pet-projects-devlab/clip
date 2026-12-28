#pragma once

#include <QString>

namespace clip::recorder {

// What a process runs. Of its command line, which may hold a password, nothing else is ever read.
struct RunningProgram {
    QString name = {}; // the name of the file; empty: it cannot be known
    bool isRunByMono = false; // then it is that of the program file, without ".exe"
};
RunningProgram runningProgram(qint64 pid);

// From the open command line of Mono. Reads only up to the end of the name.
QString fileRunByMono(int commandLine);

} // namespace clip::recorder
