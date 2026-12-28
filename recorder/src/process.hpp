#pragma once

#include <QDeadlineTimer>
#include <QObject>
#include <QSocketNotifier>
#include <QString>

#include <deque>

namespace clip::handover {

// How long something takes, in ms. In builds with the developer programs the tests can set other values in the
// environment variable CLIP_TEST_TIMES, as in "reading=3000,retry=1000".
int timeFor(const char* name, int normal);

// In builds with the developer programs: adds this name of a format to the file named by CLIP_TEST_REQUESTS, if there is one.
void noteRequest(const QByteArray& name);

// A note in the runtime folder. It says that in this login no copy was kept out because of its program, so that what Klipper
// puts back may be read. clip makes it at the start of the login; without it nothing is read of that.
inline constexpr char refillNote[] = "refills-readable";
// Takes it away for the rest of the login. From any thread.
void forbidRefills();

// Another one: the clipboard may still hold what must stay out. It holds the identity of the login and nothing else. clip
// makes it; the recorder does while clip is away, so that the next start knows it if both end before clip comes back.
inline constexpr char keptOutNote[] = "kept-out";
void noteKeptOut(const QByteArray& login, bool on);

// What waits in memory must not reach the disk. 1 instead of 0, because with 0 the content would still go to a crash
// handler that reads from a pipe.
void switchOffCrashDumps();

// For the private sockets of D-Bus, in Clip's folder among the files of the session. Makes the folder private and removes a
// socket that a killed program has left; gives the address for the new one.
QString freePrivateAddress(const QString& socketName);
void removePrivateSocket(const QString& socketName);

// The name in lists of processes. The system takes it from the file, which may have been started by its number.
void setProcessName(const char* name);

// Where the file of this program is or was. QCoreApplication does not find it when the program was started by the number
// of an open file, or when its file has been replaced.
QString programFolder();

// clip and clip-recorder start each other again, but not without end.
class RestartLimit {
public:
    // Whether another restart is allowed now; if so, it counts. At most 3 in 5 minutes.
    bool allows();
    void forget() { m_recent.clear(); }

private:
    std::deque<QDeadlineTimer> m_recent;
};

// Tells the event loop that this program is asked to end: SIGTERM, SIGINT or SIGHUP. Only one can exist.
class TerminationRequest : public QObject {
    Q_OBJECT
public:
    TerminationRequest();
    ~TerminationRequest() override;

signals:
    void received();

private:
    QSocketNotifier m_notifier;
};

} // namespace clip::handover
