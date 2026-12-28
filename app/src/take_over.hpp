#pragma once

#include "program_files.hpp"

#include <QByteArray>
#include <QObject>
#include <QProcess>
#include <QTimer>

#include <functional>
#include <memory>

namespace clip::app {

// Decides when the running Clip makes room for the version that a package has put in its place: when that one has passed
// its check, and nobody uses Clip.
class TakeOver : public QObject {
    Q_OBJECT
public:
    struct Times {
        int checkMs = handover::timeFor("check", 10'000);
        int againMs = handover::timeFor("take-over", 5'000); // between two looks whether Clip is in use
    };
    // If the files that are there now have been tried in vain, they are not tried again.
    TakeOver(ProgramFiles& files, std::function<bool()> isInUse, bool areFilesRefused);
    ~TakeOver() override;

    // The new version could start, and waits until Clip is not in use any more.
    bool isReady() const { return m_isReady; }
    void look(); // also by itself, in intervals

signals:
    void readyChanged();
    void due();

private:
    void filesChanged();
    void startCheck();
    void checkDone(bool isGood);
    void dropCheck();
    void setReady(bool on);

    ProgramFiles& m_files;
    const std::function<bool()> m_isInUse;
    const Times m_times;
    quint64 m_refused = 0;      // state of the files that is not tried again
    std::unique_ptr<QProcess> m_check;
    quint64 m_checked = 0;      // which one it is about
    QTimer m_checkLimit;
    QTimer m_again;
    bool m_isReady = false;
};

// Puts another program into this process.
class Successor {
public:
    Successor(const ProgramFiles& files, QByteArray argument);
    ~Successor();
    Successor(const Successor&) = delete;
    Successor& operator=(const Successor&) = delete;

    // Call it when everything of Qt is gone. If the new version cannot be started, this one begins anew; if that fails too, it returns.
    void run() const;

private:
    const QByteArray m_program;
    const QByteArray m_argument;
    const int m_recorderFile;
};

} // namespace clip::app
