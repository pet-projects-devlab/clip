#include "helpers.hpp"
#include "program.hpp"
#include "service_fixture.hpp"

#include <QApplication>
#include <QClipboard>
#include <QDataStream>
#include <QFile>
#include <QMimeData>
#include <QSocketNotifier>

#include <cstdio>

namespace clip::test {

namespace {

int paste()
{
    QMap<QString, QByteArray> found;
    const QMimeData* data = QApplication::clipboard()->mimeData();
    for (const QString& name : data->formats())
        found[name] = data->data(name);
    QFile out;
    if (!out.open(stdout, QIODevice::WriteOnly))
        return 1;
    QDataStream stream(&out);
    stream << found;
    return 0;
}

int copy(const QString& text)
{
    QApplication::clipboard()->setText(text);
    QSocketNotifier parent(0, QSocketNotifier::Read); // ends with the parent's end of the pipe
    QObject::connect(&parent, &QSocketNotifier::activated, qApp, &QCoreApplication::quit);
    QTimer::singleShot(0, qApp, [] {
        std::puts("copied");
        std::fflush(stdout);
    });
    return QApplication::exec();
}

// The real program, whose window is closed as soon as it shows the history.
int openAndClose()
{
    return app::runClip([](app::ClipApp& program) {
        auto* timer = new QTimer(&program);
        QObject::connect(timer, &QTimer::timeout, &program, [&program] {
            if (program.window().isUpToDate())
                program.window().close();
        });
        timer->start(20);
    });
}

} // namespace

std::optional<int> runAsHelper(int& argc, char** argv)
{
    const QByteArray mode = argc > 1 ? argv[1] : "";
    if (mode != "--paste" && mode != "--copy" && mode != "--open-and-close")
        return {};
    const QApplication app(argc, argv);
    if (mode == "--paste")
        return paste();
    return mode == "--copy" ? copy(QString::fromUtf8(argv[2])) : openAndClose();
}

OtherProgram::OtherProgram(const QString& program, const QStringList& arguments, const QStringList& unset)
{
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    for (const QString& name : unset)
        environment.remove(name);
    m_process.setProcessEnvironment(environment);
    m_process.start(program, arguments);
    REQUIRE(m_process.waitForStarted());
}

OtherProgram::~OtherProgram()
{
    m_process.closeWriteChannel();
    if (!m_process.waitForFinished(3'000)) {
        m_process.kill();
        m_process.waitForFinished();
    }
}

int OtherProgram::wait(int ms)
{
    if (!eventually([&] { return m_process.state() == QProcess::NotRunning; }, ms) || m_process.exitStatus() != QProcess::NormalExit)
        return -1;
    return m_process.exitCode();
}

void OtherProgram::waitForOutput()
{
    REQUIRE(eventually([&] { return m_process.bytesAvailable() > 0; }, 10'000));
}

QString thisProgram()
{
    return QCoreApplication::applicationFilePath();
}

QMap<QString, QByteArray> pasted()
{
    OtherProgram other(thisProgram(), {"--paste"});
    REQUIRE(other.wait() == 0);
    const QByteArray output = other.output();
    QMap<QString, QByteArray> found;
    QDataStream stream(output);
    stream >> found;
    return found;
}

} // namespace clip::test
