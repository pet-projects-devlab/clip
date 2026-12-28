#pragma once

#include "handover.hpp"
#include "offer.hpp"

#include <QDir>
#include <QLocalServer>
#include <QTemporaryDir>
#include <QTimer>

#include <map>

#include <sys/resource.h>

namespace clip::test {

// The test in the part of clip: it takes the copies of the real clip-recorder and starts it again after it gave up.
class PlayedClip {
public:
    // Without rules it does not answer a recorder until giveRules().
    enum Start { WithRules, WithoutRules };

    explicit PlayedClip(const QString& times = {}, Start start = WithRules) : m_times(times), m_holdsRules(start == WithoutRules)
    {
        REQUIRE(QDir(m_runtime.path()).mkdir("clip"));
        // In a folder without clip, or it would start the real one when this one goes away.
        REQUIRE(QFile::copy(QStringLiteral(CLIP_RECORDER), m_runtime.filePath("clip-recorder")));
        listen();
        startRecorder();
    }
    ~PlayedClip()
    {
        connection.reset();
        for (const auto& process : m_processes) {
            process->kill();
            process->waitForFinished();
        }
    }

    void listen()
    {
        QObject::connect(&m_server, &QLocalServer::newConnection, &m_server, [this] {
            connection = std::make_unique<handover::Connection>(m_server.nextPendingConnection());
            QObject::connect(connection.get(), &handover::Connection::received, connection.get(),
                             [this](const handover::Message& message) { std::visit([this](const auto& fields) { take(fields); }, message); });
        });
        REQUIRE(m_server.listen(m_runtime.path() + "/clip/recorder.sock"));
    }
    // As if clip had been killed.
    void goAway()
    {
        m_server.close();
        m_server.disconnect();
        connection.reset();
    }

    void startRecorder()
    {
        auto process = std::make_unique<QProcess>();
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert("XDG_RUNTIME_DIR", m_runtime.path());
        environment.insert("CLIP_TEST_TIMES", m_times);
        process->setProcessEnvironment(environment);
        process->setProcessChannelMode(QProcess::ForwardedChannels);
        process->setChildProcessModifier([] { // as in a system where crash dumps are off, but not for good
            const rlimit cores{0, 1};
            ::setrlimit(RLIMIT_CORE, &cores);
        });
        process->start(m_runtime.filePath("clip-recorder"), QStringList());
        REQUIRE(process->waitForStarted());
        m_processes.push_back(std::move(process));
        isReady = false;
        hasSaidHello = false;
        REQUIRE(eventually([&] { return m_holdsRules ? hasSaidHello : isReady; }, 10'000));
    }
    QProcess& recorder() { return *m_processes.back(); }
    int starts() const { return static_cast<int>(m_processes.size()); }
    QString runtime() const { return m_runtime.path(); }

    void giveRules()
    {
        m_holdsRules = false;
        connection->send(rules);
        connection->send(m_welcome);
    }

    void settle()
    {
        holdsBack = false;
        for (const quint64 number : std::exchange(m_unsettled, {}))
            connection->send(handover::Settled{number});
    }

    QStringList texts() const
    {
        QStringList result;
        for (const handover::Copy& copy : copies)
            result << QString::fromUtf8(copy.entry.formats.value(0).data);
        return result;
    }
    [[nodiscard]] bool has(const QString& text, int ms = 5'000)
    {
        return eventually([&] { return texts().contains(text); }, ms);
    }

    std::unique_ptr<handover::Connection> connection;
    QList<handover::Copy> copies;
    std::map<handover::ProblemKind, int> problems;
    bool holdsBack = false; // as if the history was locked
    bool isReady = false;
    bool hasSaidHello = false;
    handover::Rules rules{.areRefillsRead = true};
    int goodbyes = 0;

    // The number of the copy that is on the clipboard, 0 for none.
    quint64 present()
    {
        m_current.reset();
        connection->send(handover::AreYouCurrent{++m_questions});
        REQUIRE(eventually([&] { return m_current && m_current->number == m_questions; }));
        return m_current->copy;
    }

private:
    void take(const handover::Hello& hello)
    {
        if (hello.pid != m_pid)
            m_numbers.clear();
        m_pid = hello.pid;
        hasSaidHello = true;
        if (!m_holdsRules)
            giveRules();
    }
    void take(const handover::State&) { isReady = true; }
    void take(const handover::Reading& reading)
    {
        if (m_welcome.fingerprint != reading.fingerprint || !reading.isPresent) {
            m_welcome.tries = 0;
            m_welcome.isReported = false;
        }
        m_welcome.fingerprint = reading.fingerprint;
        m_welcome.keptOut = false;
    }
    void take(const handover::ReadingDone& done)
    {
        m_welcome.tries = 0;
        m_welcome.keptOut = done.result == handover::ReadingResult::KeptOut;
    }
    void take(const handover::Copy& copy)
    {
        if (m_numbers.contains(copy.number))
            return;
        m_numbers << copy.number;
        copies << copy;
        if (holdsBack)
            m_unsettled << copy.number;
        else
            connection->send(handover::Settled{copy.number});
    }
    void take(const handover::Problem& problem)
    {
        problems[problem.kind] += static_cast<int>(problem.count);
        m_welcome.isReported = true;
    }
    void take(const handover::Naming&) {}
    void take(const handover::Current& current) { m_current = current; }
    void take(const handover::Ping&) { connection->send(handover::Pong{}); }
    void take(const handover::Goodbye& goodbye)
    {
        ++goodbyes;
        if (goodbye.reason != handover::Farewell::GaveUp)
            return;
        ++m_welcome.tries;
        QTimer::singleShot(0, &m_server, [this] { startRecorder(); });
    }
    template <class T>
    void take(const T&) { FAIL("not a message of a recorder"); }

    const QString m_times;
    bool m_holdsRules;
    QTemporaryDir m_runtime;
    QLocalServer m_server;
    std::vector<std::unique_ptr<QProcess>> m_processes;
    handover::Welcome m_welcome;
    qint64 m_pid = 0;
    QList<quint64> m_numbers;
    QList<quint64> m_unsettled;
    quint64 m_questions = 0;
    std::optional<handover::Current> m_current;
};

} // namespace clip::test
