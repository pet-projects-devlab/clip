#pragma once

#include <QDeadlineTimer>
#include <QObject>
#include <QSocketNotifier>

#include <deque>

namespace clip::handover {

// How long something takes, in ms. In builds with the developer programs the tests can set other values in the
// environment variable CLIP_TEST_TIMES, as in "reading=3000,retry=1000".
int timeFor(const char* name, int normal);

// In builds with the developer programs: adds this name of a format to the file named by CLIP_TEST_REQUESTS, if there is one.
void noteRequest(const QByteArray& name);

// What waits in memory must not reach the disk. 1 instead of 0, because with 0 the content would still go to a crash
// handler that reads from a pipe.
void switchOffCrashDumps();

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
