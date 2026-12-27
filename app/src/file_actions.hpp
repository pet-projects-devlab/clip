#pragma once

#include "file_checker.hpp"

namespace clip::app {

// What has been found out about a file that shall be opened.
struct Examined {
    enum class Answer { Allowed, Program, UnknownType, NotFound };
    Answer answer = Answer::UnknownType;
    bool isFolder = false;
    QByteArray path; // the one that was looked at, without links
};
using Examine = std::function<Examined(const QByteArray& path)>; // may take for ever
// Reads the first 4 KB. Programs are recognised by what is in them and by their names, not by the permission alone,
// because on many USB drives every file has it.
Examined examineFile(const QByteArray& path);

// Opens copied files with the programs of the desktop and shows them in their folder, but never starts a program.
class FileActions : public QObject {
    Q_OBJECT
public:
    enum class Outcome { Done, Program, UnknownType, Elsewhere, NoAnswer, FileNotFound, FolderNotFound, NoXdgOpen, NoFileManager };
    using Callback = std::function<void(Outcome)>;

    FileActions(FileChecker& checker, Examine examine, int fileManagerMs);

    // One at a time: until the first has ended, further ones are not begun.
    void open(const FileDetails& file, Callback done);
    void show(const FileDetails& file, Callback done);
    bool isBusy() const { return m_busy != nullptr; }
    void cancel(); // whatever is still found out is not used

private:
    void begin(Callback done);
    void end(Outcome outcome);
    void showInFileManager(const QByteArray& address, std::function<void()> otherwise);
    void openFolder(const QByteArray& path);
    Outcome openPath(const QByteArray& path);

    FileChecker& m_checker;
    const Examine m_examine;
    const int m_fileManagerMs;
    std::unique_ptr<QObject> m_busy; // whose questions they are
    Callback m_done;
};

} // namespace clip::app
