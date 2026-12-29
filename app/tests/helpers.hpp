#pragma once

#include <QByteArray>
#include <QMap>
#include <QProcess>
#include <QStringList>

#include <optional>

namespace clip::test {

// If the arguments ask for it, runs as "another program" and returns its exit code.
std::optional<int> runAsHelper(int& argc, char** argv);

// Another program. This one goes on handling events, because it may have to hand over the clipboard.
class OtherProgram {
public:
    OtherProgram(const QString& program, const QStringList& arguments, const QStringList& unset = {});
    ~OtherProgram();
    // Its exit code, -1 if it did not end by itself.
    int wait(int ms = 10'000);
    QByteArray output() { return m_process.readAllStandardOutput(); }
    QByteArray errors() { return m_process.readAllStandardError(); }
    void kill() { m_process.kill(), m_process.waitForFinished(); } // as after a crash
    // Waits until it has said something.
    void waitForOutput();
    qint64 pid() const { return m_process.processId(); }
    void write(const QByteArray& input) { m_process.write(input); }

private:
    QProcess m_process;
};

QString thisProgram();

// What another program finds on the clipboard: names and bytes.
QMap<QString, QByteArray> pasted();

// Another program copies this text and holds it as long as the object lives.
class OtherCopy : public OtherProgram {
public:
    explicit OtherCopy(const QString& text) : OtherProgram(thisProgram(), {"--copy", text}) { waitForOutput(); }
};

} // namespace clip::test
