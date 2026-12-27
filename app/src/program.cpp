#include "program.hpp"

#include <QApplication>
#include <QClipboard>
#include <QDBusAbstractAdaptor>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusError>
#include <QDBusMessage>
#include <QLibraryInfo>
#include <QSessionManager>
#include <QThread>
#include <QTranslator>

#include <cstdio>

namespace clip::app {

namespace {

const QString busName = QStringLiteral("org.clip.Clip");
const QString busPath = QStringLiteral("/org/clip/Clip");
const QString busInterface = QStringLiteral("org.freedesktop.Application");
const QString tokenName = QStringLiteral("activation-token");

// What a second start calls: the part of the desktops' common interface that Clip needs.
class Activation : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.Application")
public:
    explicit Activation(ClipApp* program) : QDBusAbstractAdaptor(program), m_program(program) {}

public slots:
    void Activate(const QVariantMap& platformData) { m_program->activate(platformData.value(tokenName).toString()); }

private:
    ClipApp* const m_program;
};

} // namespace

ClipApp::ClipApp(const QString& historyPath, Language language)
    : m_service(std::make_unique<HistoryService>(historyPath)),
      m_window(std::make_unique<MainWindow>(*m_service, m_scheme, Wording(language), [] { return QDateTime::currentDateTime(); },
                                            MainWindow::Timings())),
      m_recording(std::make_unique<Recording>(
          *m_service, [this] { return m_window->isVisible() && !m_window->isMinimized(); }, Recording::Settings()))
{
    m_scheme.followDesktop();
    new Activation(this);
    // Later, because the window is still visible while it is being closed.
    connect(m_window.get(), &MainWindow::closed, this, &ClipApp::endIfUnused, Qt::QueuedConnection);
    connect(m_service.get(), &HistoryService::changesDone, this, &ClipApp::endIfUnused, Qt::QueuedConnection);
    connect(QApplication::clipboard(), &QClipboard::dataChanged, this, &ClipApp::endIfUnused, Qt::QueuedConnection);
}

ClipApp::~ClipApp()
{
    if (m_isRunning) {
        QDBusConnection bus = QDBusConnection::sessionBus();
        bus.unregisterService(busName);
        bus.unregisterObject(busPath);
    }
}

ClipApp::Start ClipApp::start()
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected() || !bus.registerObject(busPath, this))
        return Start::NoBus;
    // The Clip that has the name may be just ending; then it is this one's turn.
    Start failure = Start::NoBus;
    for (int attempt = 0; attempt < 10; ++attempt) {
        const auto name = bus.interface()->registerService(busName);
        if (!name.isValid())
            break;
        if (name.value() == QDBusConnectionInterface::ServiceRegistered) {
            m_isRunning = true;
            m_recording->start();
            m_window->openHistory();
            m_window->showFresh();
            return Start::Running;
        }
        QDBusMessage call = QDBusMessage::createMethodCall(busName, busPath, busInterface, QStringLiteral("Activate"));
        call << QVariantMap{{tokenName, qEnvironmentVariable("XDG_ACTIVATION_TOKEN")}};
        const QDBusMessage answer = bus.call(call, QDBus::Block, 5'000);
        if (answer.type() == QDBusMessage::ReplyMessage)
            return Start::HandedOver;
        failure = Start::NoAnswer;
        if (const auto error = QDBusError(answer).type(); error == QDBusError::NoReply || error == QDBusError::Timeout)
            break; // it hangs; asking again would only take longer
        QThread::msleep(100);
    }
    bus.unregisterObject(busPath);
    return failure;
}

void ClipApp::activate(const QString& token)
{
    if (!token.isEmpty())
        qputenv("XDG_ACTIVATION_TOKEN", token.toUtf8()); // Qt takes it from there
    m_window->showFresh();
}

void ClipApp::endIfUnused()
{
    // On Linux copied data disappears with its program.
    if (!m_isRunning || m_window->isVisible() || m_service->hasWaitingChanges() || QApplication::clipboard()->ownsClipboard())
        return;
    m_isRunning = false;
    QDBusConnection bus = QDBusConnection::sessionBus();
    bus.unregisterService(busName); // from here on a new start makes its own window
    bus.unregisterObject(busPath);
    emit finished();
}

int runClip(const std::function<void(ClipApp&)>& started)
{
    QApplication::setApplicationName(QStringLiteral("clip"));
    QApplication::setApplicationDisplayName(QStringLiteral("Clip"));
    QApplication::setDesktopFileName(QStringLiteral("org.clip.Clip"));
    QApplication::setStyle(QStringLiteral("Fusion"));
    QApplication::setQuitOnLastWindowClosed(false);
    // A restored session must not start it again.
    const auto neverRestart = [](QSessionManager& session) { session.setRestartHint(QSessionManager::RestartNever); };
    QObject::connect(qApp, &QGuiApplication::commitDataRequest, qApp, neverRestart, Qt::DirectConnection);
    QObject::connect(qApp, &QGuiApplication::saveStateRequest, qApp, neverRestart, Qt::DirectConnection);

    const Language language = languageFor(QLocale::system().uiLanguages());
    QTranslator ofQt; // for what Qt itself says, if the system has it
    if (language == Language::Russian && ofQt.load(QStringLiteral("qtbase_ru"), QLibraryInfo::path(QLibraryInfo::TranslationsPath)))
        QCoreApplication::installTranslator(&ofQt);

    ClipApp program(defaultHistoryPath(), language);
    switch (program.start()) {
    case ClipApp::Start::HandedOver:
        return 0;
    case ClipApp::Start::NoBus:
        std::fputs("clip: no connection to the D-Bus session bus\n", stderr);
        return 1;
    case ClipApp::Start::NoAnswer:
        std::fputs("clip: Clip is running but does not answer\n", stderr);
        return 1;
    case ClipApp::Start::Running:
        break;
    }
    QObject::connect(&program, &ClipApp::finished, qApp, &QCoreApplication::quit);
    if (started)
        started(program);
    return QApplication::exec();
}

} // namespace clip::app

#include "program.moc"
