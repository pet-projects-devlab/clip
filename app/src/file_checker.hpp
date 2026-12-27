#pragma once

#include "clip/history_store.hpp"

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QTimer>

#include <any>
#include <functional>
#include <map>
#include <memory>

namespace clip::app {

// What looking up a path has given.
struct FileFacts {
    enum class Found { Yes, No, Unknown };
    Found found = Found::Unknown;
    bool isFolder = false;
    qint64 size = 0;
    qint64 modifiedMs = 0;
};
using LookUp = std::function<FileFacts(const QByteArray& path)>; // may take for ever
FileFacts statFile(const QByteArray& path); // follows links, opens nothing

struct Drive {
    QByteArray folder; // where it is mounted
    bool isNetwork = false;
};
using Drives = std::function<QList<Drive>()>;
QList<Drive> parseDrives(const QByteArray& mountInfo); // of /proc/self/mountinfo
QList<Drive> readDrives();

enum class FileState {
    Unknown,
    InPlace, // but nothing was known at copy time to compare it with, or it is a folder
    Unchanged,
    Changed,
    NotFound,
    NotChecked // it did not answer, may not be looked up, or is not on this computer
};
struct FileNow {
    FileState state = FileState::Unknown;
    bool isFolder = false;
    std::optional<qint64> size;
    std::optional<qint64> modifiedMs;
    bool operator==(const FileNow&) const = default;
};
FileNow compare(const FileDetails& atCopyTime, const FileFacts& now);

// Looks up files in threads that may hang without harm: nobody waits for them, and a folder or network drive that does
// not answer is not asked for anything else until it does.
class FileChecker : public QObject {
    Q_OBJECT
public:
    enum class Priority { Action, Selected, Rows };
    using Callback = std::function<void(const QList<FileNow>&)>;

    explicit FileChecker(LookUp lookUp = statFile, Drives drives = readDrives, int slowMs = 2'000);
    ~FileChecker() override;

    // May answer several times: after two seconds at the latest, and again when more is known.
    void check(const QList<FileDetails>& files, Priority priority, QObject* context, Callback callback);
    void cancelAll(const QObject* context); // what it has asked with check()

    // Does something with a path in one of the threads. Empty if there is no answer in time; it is not used later either.
    template <class T>
    void examine(const QByteArray& path, std::function<T()> work, QObject* context, std::function<void(const std::optional<T>&)> callback)
    {
        examineAny(path, [work = std::move(work)] { return std::any(work()); }, context, [callback = std::move(callback)](const std::any& result) {
            callback(result.has_value() ? std::optional<T>(std::any_cast<T>(result)) : std::nullopt);
        });
    }

    bool isOnNetwork(const QByteArray& uri) const;
    // Empty for everything that is not a file of this computer.
    static std::optional<QByteArray> localPath(const QByteArray& uri);

private:
    struct Threads;
    struct Request {
        const QObject* asker = nullptr;
        QPointer<QObject> context;
        Callback callback;
        QList<FileDetails> files;
        QList<QByteArray> paths; // of the files that are not answered yet, else empty
        QList<QByteArray> places;
        QList<FileNow> now;
        std::unique_ptr<QTimer> timer; // until it delivers what it has
        bool isLate = false;           // it has done that
        bool isDone() const;
    };

    void examineAny(const QByteArray& path, std::function<std::any()> work, QObject* context, std::function<void(const std::any&)> callback);
    void arrived(const QByteArray& path, const FileFacts& facts);
    void deliver(quint64 number);
    bool isStuck(const Request& request) const;
    QByteArray placeOf(const QByteArray& path) const; // the folder, or the drive on the network
    const Drive* driveOf(const QByteArray& path) const;

    const LookUp m_lookUp;
    const Drives m_readDrives;
    const int m_slowMs;
    mutable QList<Drive> m_drives;
    mutable QElapsedTimer m_drivesAge;
    std::map<quint64, Request> m_requests;
    QHash<QByteArray, quint64> m_asked; // paths and the numbers of their jobs
    std::shared_ptr<Threads> m_threads;
};

} // namespace clip::app
