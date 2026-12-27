#include "kgui_source.hpp"
#include "link.hpp"
#include "process.hpp"

#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLockFile>
#include <QThread>

#include <cstdio>

using namespace clip;

int main(int argc, char** argv)
{
    handover::switchOffCrashDumps();
    const QGuiApplication app(argc, argv);
    QGuiApplication::setQuitOnLastWindowClosed(false);

    const QString folder = QFileInfo(handover::socketPath()).path();
    QDir().mkdir(folder, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    if (!QFileInfo(folder).isDir()) {
        std::fputs("clip-recorder: no access to the runtime folder\n", stderr);
        return 1;
    }
    // One that is just ending gets the time for it.
    QLockFile only(folder + QStringLiteral("/recorder.lock"));
    only.setStaleLockTime(0);
    if (!only.tryLock(2'000))
        return 4;

    QThread linkThread;
    recorder::Link link;
    link.moveToThread(&linkThread);
    std::unique_ptr<recorder::KguiSource> source;
    std::unique_ptr<recorder::Reader> reader;
    recorder::Limits limits;
    limits.readingMs = handover::timeFor("reading", limits.readingMs);
    limits.retryMs = handover::timeFor("retry", limits.retryMs);
    limits.changes = handover::timeFor("changes", limits.changes);
    QObject::connect(&link, &recorder::Link::welcomed, &app, [&](const handover::Welcome& known) {
        source = std::make_unique<recorder::KguiSource>();
        link.setState({handover::RecorderState::Recording, {}});
        reader = std::make_unique<recorder::Reader>(*source, link, limits);
        reader->begin(known);
    });
    QObject::connect(&linkThread, &QThread::started, &link, &recorder::Link::start);
    linkThread.start();
    const int result = QGuiApplication::exec();
    linkThread.quit();
    linkThread.wait();
    return result;
}
