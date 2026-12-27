#pragma once

#include <QStringList>

namespace clip::test {

// Notes which files under a folder this process looks up, opens or reads the details of, whoever asks: the test
// program has its own versions of the functions of the C library, which note the name and call the real one.
class FileWatch {
public:
    explicit FileWatch(const QString& folder);
    ~FileWatch();
    QStringList touched() const;
    QStringList opened() const; // those of them that were opened, to read or to list what is in them
};

} // namespace clip::test
