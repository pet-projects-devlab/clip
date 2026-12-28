#pragma once

#include "process.hpp"

#include <QObject>
#include <QTimer>

#include <functional>
#include <optional>
#include <utility>

#include <sys/stat.h>

namespace clip::app {

// What has happened to the program files of the running Clip: a package may have replaced or removed them.
class ProgramFiles : public QObject {
    Q_OBJECT
public:
    struct Paths {
        QString program;
        QString recorder;
        QString desktopEntry; // empty if there is none, as in a build folder
        QString running = QStringLiteral("/proc/self/exe"); // the file of the running program, wherever it is now
    };
    struct Times {
        int lookMs = handover::timeFor("files-look", 30'000);
        int settleMs = handover::timeFor("files-settle", 60'000);
        int goneMs = handover::timeFor("files-gone", 600'000);
        std::function<qint64()> now = &sinceBoot; // in ms, also while the computer sleeps
    };
    static Paths installed();
    static qint64 sinceBoot();

    explicit ProgramFiles(const Paths& paths = installed()) : ProgramFiles(paths, Times()) {}
    // The file of the recorder is opened, unless it is handed in because it has no name any more.
    ProgramFiles(const Paths& paths, const Times& times, int recorderFile = -1, QObject* parent = nullptr);
    ~ProgramFiles() override;

    // Another file is in the place of one that belongs to the running Clip.
    bool isReplaced() const { return m_now.isReplaced; }
    // Replaced, both are there, and nothing has changed for some time.
    bool isSettled() const { return m_now.isSettled; }
    // There is no file of clip.
    bool isMissing() const { return m_now.isMissing; }
    // All files have been missing for so long that the package must have been removed.
    bool isRemoved() const { return m_now.isRemoved; }
    // The file of the recorder of this version, even if it was replaced or removed; -1 if there was none.
    int recorderFile() const { return m_recorderFile; }
    QString program() const { return m_paths.program; }
    // What starts the recorder of this version, whether its file still has its name or not.
    QString ownRecorder() const;
    // Whether this process runs a recorder of another version, the file of which has been replaced or removed.
    bool isForeignRecorder(qint64 pid) const;
    // Another number each time that a look has found other files, never 0.
    quint64 state() const { return m_state; }

    void look(); // also by itself, in intervals

signals:
    void changed();

private:
    struct Identity {
        dev_t device = 0;
        ino_t inode = 0;
        off_t size = 0;
        qint64 changedNs = 0;
        bool operator==(const Identity&) const = default;
        bool isSameFile(const Identity& other) const { return device == other.device && inode == other.inode; }
    };
    struct Known {
        bool isReplaced = false, isSettled = false, isMissing = false, isRemoved = false;
        bool operator==(const Known&) const = default;
    };
    using Found = std::optional<Identity>;
    static Found identity(const QString& path);

    const Paths m_paths;
    const Times m_times;
    int m_recorderFile = -1;
    Found m_ownProgram, m_ownRecorder;
    Found m_program, m_recorder; // at the last look
    std::optional<qint64> m_lastLook;
    quint64 m_state = 0;
    qint64 m_sameSince = 0;
    std::optional<qint64> m_goneSince;
    Known m_now;
    QTimer m_timer;
};

} // namespace clip::app
