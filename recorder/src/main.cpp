#include "extension_source.hpp"
#include "kgui_source.hpp"
#include "link.hpp"
#include "process.hpp"
#include "wayland_access.hpp"

#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLockFile>
#include <QThread>

#include <atomic>
#include <cstdio>

using namespace clip;

int main(int argc, char** argv)
{
    handover::switchOffCrashDumps();
    handover::setProcessName("clip-recorder");
    if (handover::hasArgument(argc, argv, "--version")) {
        std::printf("clip-recorder %s\n", handover::version);
        return 0;
    }
    if (handover::hasArgument(argc, argv, "--check"))
        return handover::checkQt("clip-recorder", argc, argv);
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
    auto* const inThread = new recorder::Link;
    recorder::Link& link = *inThread;
    link.moveToThread(&linkThread);
    QObject::connect(&linkThread, &QThread::finished, inThread, &QObject::deleteLater); // in that thread, where its timers run
    std::unique_ptr<recorder::ClipboardSource> source;
    recorder::ExtensionSource* extension = nullptr; // the source, if it is one
    std::unique_ptr<recorder::Reader> reader;
    std::atomic<recorder::Reader*> forLink = nullptr;
    std::atomic<bool> isPaused = false;
    recorder::Limits limits;
    limits.readingMs = handover::timeFor("reading", limits.readingMs);
    limits.retryMs = handover::timeFor("retry", limits.retryMs);
    limits.loginMs = handover::timeFor("login", limits.loginMs);
    limits.changes = handover::timeFor("changes", limits.changes);
    QObject::connect(&link, &recorder::Link::welcomed, &app, [&](const handover::Welcome& known) {
        if (recorder::KguiSource::isSupported()) {
            source = std::make_unique<recorder::KguiSource>();
            const bool fits = !QGuiApplication::platformName().startsWith(u"wayland") || handover::waylandConnection();
            link.setState({handover::RecorderState::Recording, fits ? QString() : QString(handover::otherQt)});
        } else if (recorder::ExtensionSource::isSupported()) {
            auto made = std::make_unique<recorder::ExtensionSource>();
            extension = made.get();
            link.setState(extension->state());
            QObject::connect(extension, &recorder::ExtensionSource::stateChanged, &app,
                             [&link](const handover::State& state) { link.setState(state); });
            source = std::move(made);
        } else {
            link.setState({handover::RecorderState::Unsupported, {}});
            QMetaObject::invokeMethod(&link, [&link] { link.finish(1'000); }, Qt::QueuedConnection);
            return;
        }
        reader = std::make_unique<recorder::Reader>(*source, link, limits);
        forLink = reader.get();
        isPaused = isPaused || known.paused;
        if (isPaused)
            reader->setPaused(true); // it may have come after `known`
        reader->begin(known);
    });
    // A pause counts at once, even while the reader waits for a program.
    QObject::connect(&link, &recorder::Link::pauseChanged, &link, [&](bool on) {
        isPaused = on;
        if (recorder::Reader* const current = forLink; on && current)
            current->setPaused(true);
    }, Qt::DirectConnection);
    // It ends only after the changes from before have been handled, because they belong to the pause.
    QObject::connect(&link, &recorder::Link::pauseChanged, &app, [&](bool on) {
        if (on)
            return;
        QCoreApplication::processEvents();
        const auto goOn = [&] {
            if (reader && !isPaused)
                reader->setPaused(false);
        };
        if (extension)
            extension->afterWaitingReports(goOn);
        else
            goOn();
    }, Qt::QueuedConnection);
    QObject::connect(&link, &recorder::Link::currentAsked, &app, [&](quint64 question) {
        if (reader)
            reader->askCurrent([&link, question](quint64 copy) { link.answerCurrent(question, copy); });
        else
            link.answerCurrent(question, 0);
    }, Qt::QueuedConnection);
    QObject::connect(&link, &recorder::Link::finished, &app, &QCoreApplication::quit, Qt::QueuedConnection);
    const handover::TerminationRequest termination;
    QObject::connect(&termination, &handover::TerminationRequest::received, &link, [&link] { link.finish(1'000); });
    QObject::connect(&linkThread, &QThread::started, &link, &recorder::Link::start);
    linkThread.start();
    const int result = QGuiApplication::exec();
    linkThread.quit();
    linkThread.wait();
    return result;
}
