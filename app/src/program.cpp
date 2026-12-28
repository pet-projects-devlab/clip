#include "program.hpp"
#include "gnome_desktop.hpp"
#include "paste_gnome.hpp"
#include "paste_kwin.hpp"
#include "paste_x11.hpp"
#include "plain_paste.hpp"

#include <KWindowSystem>
#include <KX11Extras>

#include <QApplication>
#include <QDBusAbstractAdaptor>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusError>
#include <QDBusMessage>
#include <QLibraryInfo>
#include <QSessionManager>
#include <QThread>
#include <QTranslator>
#include <QWindow>

#include <cstdio>
#include <utility>

namespace clip::app {

namespace {

const QString busName = QStringLiteral("org.clip.Clip");
const QString busPath = QStringLiteral("/org/clip/Clip");
const QString busInterface = QStringLiteral("org.freedesktop.Application");
const QString tokenName = QStringLiteral("activation-token");
const QString quickAction = QStringLiteral("quick");
const QString plainAction = QStringLiteral("paste-plain");
const QString settingsAction = QStringLiteral("settings");

void takeToken(const QString& token)
{
    if (!token.isEmpty())
        qputenv("XDG_ACTIVATION_TOKEN", token.toUtf8()); // Qt takes it from there
}

// As Qt gives it to the desktop.
QString titleOnDesktop(const QWidget& window)
{
    const QString title = window.windowTitle(), program = QGuiApplication::applicationDisplayName();
    return title.endsWith(program) ? title : title + QStringLiteral(" — ") + program;
}

// What a second start calls: the part of the desktops' common interface that Clip needs.
class Activation : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.Application")
public:
    explicit Activation(ClipApp* program) : QDBusAbstractAdaptor(program), m_program(program) {}

public slots:
    void Activate(const QVariantMap& platformData) { m_program->activate(platformData.value(tokenName).toString()); }
    void ActivateAction(const QString& name, const QVariantList&, const QVariantMap& platformData, const QDBusMessage& call)
    {
        if (name == quickAction)
            m_program->toggleQuick(platformData.value(tokenName).toString());
        else if (name == plainAction)
            m_program->pastePlain();
        else if (name == settingsAction)
            m_program->openSettings(platformData.value(tokenName).toString());
        else
            answerUnknown(name, call); // so that the start of a newer Clip learns that it is not done
    }

private:
    static void answerUnknown(const QString& name, const QDBusMessage& call)
    {
        call.setDelayedReply(true);
        QDBusConnection::sessionBus().send(call.createErrorReply(QDBusError::InvalidArgs, name));
    }

    ClipApp* const m_program;
};

} // namespace

ClipApp::ClipApp(const QString& historyPath, Language language, const Recording::Settings& settings, const QString& settingsPath)
    : m_service(std::make_unique<HistoryService>(historyPath)),
      m_window(std::make_unique<MainWindow>(*m_service, m_scheme, Wording(language), [] { return QDateTime::currentDateTime(); },
                                            MainWindow::Timings())),
      m_quick(std::make_unique<QuickWindow>(*m_service, m_scheme, Wording(language), [] { return QDateTime::currentDateTime(); },
                                            m_window->pictures(), m_window->files(), m_window->icons(), 32, QuickWindow::Timings())),
      m_recording(std::make_unique<Recording>(*m_service, [this] { return isWindowVisible(); }, settings)),
      m_wording(language), m_settingsPath(settingsPath)
{
    m_scheme.followDesktop();
    if (KWindowSystem::isPlatformWayland() && qgetenv("XDG_CURRENT_DESKTOP").split(':').contains("GNOME")) {
        m_gnome = std::make_unique<GnomeDesktop>();
        m_quick->bringWith([this] { return bringOnGnome(*m_quick, true); });
        m_window->bringWith([this] { return bringOnGnome(*m_window, false); });
    }
    const auto entries = [this] { return m_window->icons().entries(); };
    if (m_gnome)
        m_pasteDesktop = std::make_unique<PasteGnome>(*m_gnome, entries);
    else if (KWindowSystem::isPlatformWayland())
        m_pasteDesktop = std::make_unique<PasteKWin>(m_plasmaWindows, entries);
    else if (KWindowSystem::isPlatformX11())
        m_pasteDesktop = std::make_unique<PasteX11>(entries);
    else
        m_pasteDesktop = std::make_unique<NoPasteDesktop>();
    m_paste = std::make_unique<Paste>(*m_pasteDesktop);
    connect(m_paste.get(), &Paste::readerUnknown, this, [this] {
        std::fprintf(stderr, "clip: paste into %s: the asking program could not be found\n", qUtf8Printable(m_paste->request().target.program));
    });
    if (auto* gnome = qobject_cast<PasteGnome*>(m_pasteDesktop.get())) {
        m_paste->findReaderWith([](qint64) {}, [gnome](const std::function<void(ReaderIs)>& answer) { answer(gnome->reader()); });
        m_paste->proveWith([gnome](qint64 askedAt, qint64 pressedAt) { return gnome->isProvedByTime(askedAt, pressedAt); });
    } else if (auto* x11 = qobject_cast<PasteX11*>(m_pasteDesktop.get())) {
        m_paste->findReaderWith([](qint64) {}, [x11](const std::function<void(ReaderIs)>& answer) { x11->findReader(answer); });
    } else if (m_pasteDesktop->access() != PasteDesktop::Access::None) {
        m_readers = std::make_unique<ReaderLookup>();
        m_paste->findReaderWith([this](qint64 pid) { m_readers->prepare(pid); }, [this](const std::function<void(ReaderIs)>& answer) {
            m_readers->find([answer](Reader reader) {
                switch (reader.kind) {
                case Reader::Kind::Target:
                case Reader::Kind::KWin: answer(ReaderIs::Target); break; // it gives nothing to X11 while a Wayland window is active
                case Reader::Kind::Other: answer(ReaderIs::Other); break;
                case Reader::Kind::NotFound: answer(ReaderIs::Unknown); break;
                }
            });
        });
    }
    connect(m_pasteDesktop.get(), &PasteDesktop::changed, this, [this] {
        if (m_pasteDesktop->access() == PasteDesktop::Access::Refused && !std::exchange(m_isRefusalNoted, true))
            std::fputs("clip: KWin does not let Clip paste\n", stderr);
    });
    connect(&m_window->icons(), &ProgramIcons::entriesRead, m_pasteDesktop.get(), &PasteDesktop::programsKnown);
    m_window->icons().prepare();
    m_quick->pasteWith(*m_pasteDesktop, *m_paste);
    m_window->attach(*m_pasteDesktop, *m_paste);
    if (!m_gnome)
        m_plain = std::make_unique<PlainPaste>(*m_service, *m_recording, *m_pasteDesktop, *m_paste, m_wording);
    new Activation(this);
    m_window->attach(*m_recording);
    if (m_gnome) {
        connect(m_gnome.get(), &GnomeDesktop::connected, m_recording.get(), [this] { m_recording->setDesktopConnected(true); });
        connect(m_gnome.get(), &GnomeDesktop::disconnected, m_recording.get(), [this] { m_recording->setDesktopConnected(false); });
        m_recording->setDesktopConnected(false);
    }
    connect(m_recording.get(), &Recording::finished, this, &ClipApp::finished);
    connect(m_window.get(), &MainWindow::quitWanted, this, &ClipApp::quit);
    connect(m_window.get(), &MainWindow::settingsWanted, this, [this] { openSettings(); });
    connect(m_recording.get(), &Recording::saved, m_quick.get(), &QuickWindow::copySaved);
    connect(m_quick.get(), &QuickWindow::historyWanted, m_window.get(), [this](const QString& words) {
        qunsetenv("XDG_ACTIVATION_TOKEN"); // that of the command, which the small window may have left; Clip has the keyboard now
        m_window->showWith(words);
    });
    const auto closed = [this] {
        if (!isWindowVisible())
            m_recording->windowClosed();
    };
    // While the signals are sent the windows are still visible.
    connect(m_window.get(), &MainWindow::closed, m_recording.get(), closed, Qt::QueuedConnection);
    connect(m_quick.get(), &QuickWindow::closed, m_recording.get(), closed, Qt::QueuedConnection);
}

bool ClipApp::isWindowVisible() const
{
    return (m_window->isVisible() && !m_window->isMinimized()) || m_quick->isVisible();
}

ClipApp::~ClipApp()
{
    m_hotkeys.reset();
    delete m_settingsWindow.data();
    m_retention.reset();
    m_notification.reset();
    m_tray.reset();
    m_plain.reset();
    m_recording.reset(); // its socket goes before the name on the bus, or the next Clip could lose its own
    if (m_gnome)
        m_gnome->stop(); // for the same reason
    if (m_isRunning) {
        QDBusConnection bus = QDBusConnection::sessionBus();
        bus.unregisterService(busName);
        bus.unregisterObject(busPath);
    }
}

ClipApp::Start ClipApp::start(Show show)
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
            if (m_gnome && !m_gnome->listen())
                std::fputs("clip: the extension cannot connect\n", stderr);
            m_pasteDesktop->releaseLeftKeys();
            // Not earlier: a damaged file is renamed, and it may belong to the Clip that runs.
            m_settings = std::make_unique<Settings>(m_settingsPath);
            m_retention = std::make_unique<Retention>(*m_service, m_recording.get(), *m_settings);
            m_window->attach(*m_retention);
            if (m_settings->damagedFile())
                m_window->showSettingsSetAside(*m_settings->damagedFile());
            m_recording->start();
            m_tray = std::make_unique<Tray>(*m_recording, m_wording);
            connect(m_tray.get(), &Tray::openWanted, this, &ClipApp::openFromTray);
            connect(m_tray.get(), &Tray::settingsWanted, this, [this] {
                openSettings();
                bringForward(*m_settingsWindow);
            });
            connect(m_tray.get(), &Tray::quitWanted, this, &ClipApp::quit);
            m_notification = std::make_unique<TroubleNotification>(*m_recording, *m_window, m_wording, bus);
            connect(m_notification.get(), &TroubleNotification::openWanted, this, &ClipApp::activate);
            m_hotkeys = Hotkeys::forDesktop(m_wording, m_gnome.get());
            connect(m_hotkeys.get(), &Hotkeys::pressed, this, &ClipApp::hotkeyPressed);
            m_window->attach(*m_hotkeys);
            m_window->openHistory();
            if (show == Show::Window)
                m_window->showFresh();
            else if (show == Show::Quick)
                m_quick->open();
            else if (show == Show::PastePlain)
                pastePlain(); // nothing is known of the present copy, and that is said
            else if (show == Show::Settings)
                openSettings();
            return Start::Running;
        }
        if (show == Show::Nothing) {
            bus.unregisterObject(busPath);
            return Start::HandedOver;
        }
        const QString action = show == Show::Quick ? quickAction
            : show == Show::PastePlain             ? plainAction
            : show == Show::Settings               ? settingsAction
                                                   : QString();
        QDBusMessage call = QDBusMessage::createMethodCall(busName, busPath, busInterface,
                                                           action.isEmpty() ? QStringLiteral("Activate") : QStringLiteral("ActivateAction"));
        if (!action.isEmpty())
            call << action << QVariantList();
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
    takeToken(token);
    m_window->showFresh();
}

void ClipApp::openSettings(const QString& token)
{
    if (!m_retention)
        return;
    takeToken(token);
    if (!m_settingsWindow) {
        m_settingsWindow = new SettingsWindow(*m_retention, m_scheme, m_wording, [] { return QDateTime::currentDateTime(); });
        m_settingsWindow->setAttribute(Qt::WA_DeleteOnClose);
    }
    m_settingsWindow->setWindowState(m_settingsWindow->windowState() & ~Qt::WindowMinimized);
    m_settingsWindow->show();
    m_settingsWindow->raise();
    m_settingsWindow->activateWindow();
}

void ClipApp::toggleQuick(const QString& token)
{
    if (!m_quick->isVisible())
        takeToken(token);
    m_quick->toggle();
}

void ClipApp::pastePlain()
{
    if (m_plain)
        m_plain->start();
    else
        m_refusal.show(m_wording(text::plainOnGnome));
}

void ClipApp::endPaste() { m_paste->end(); }

void ClipApp::hotkeyPressed(Function function)
{
    if (function == Function::Quick) {
        m_quick->toggle();
        return;
    }
    if (function == Function::Plain) {
        pastePlain();
        return;
    }
    m_window->showFresh();
    if (m_gnome)
        return;
    if (KWindowSystem::isPlatformX11())
        KX11Extras::forceActiveWindow(m_window->winId());
    else
        m_plasmaWindows.activateOwn();
}

// GNOME would only tell that Clip is ready.
bool ClipApp::bringOnGnome(QWidget& window, bool isCentred)
{
    if (!m_gnome || !m_gnome->isConnected())
        return false;
    m_gnome->show(titleOnDesktop(window), isCentred, [window = QPointer(&window)](bool isShown) {
        if (!isShown && window && window->isVisible() && !window->isActiveWindow())
            window->activateWindow();
    });
    return true;
}

void ClipApp::openFromTray()
{
    m_window->showFresh();
    bringForward(*m_window);
}

void ClipApp::bringForward(QWidget& window)
{
    // Plasma's own code for the tray gives the right to come forward only to this library.
    if (KWindowSystem::isPlatformWayland() && qgetenv("XDG_CURRENT_DESKTOP").split(':').contains("KDE"))
        KWindowSystem::activateWindow(window.windowHandle());
}

void ClipApp::quit()
{
    m_paste->end(); // no key stays down
    if (m_tray)
        m_tray->hide();
    if (m_settingsWindow)
        m_settingsWindow->close();
    m_window->close();
    m_quick->dismiss();
    m_recording->finish(5'000);
}

int runClip(ClipApp::Show show, const std::function<void(ClipApp&)>& started)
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

    Recording::Settings settings;
    settings.isSessionStart = show == ClipApp::Show::Nothing && qgetenv("XDG_CURRENT_DESKTOP").split(':').contains("KDE");
    ClipApp program(defaultHistoryPath(), language, settings);
    switch (program.start(show)) {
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
    QObject::connect(&program, &ClipApp::finished, qApp, &QCoreApplication::quit, Qt::QueuedConnection);
    // The end of the session. Deleted entries are erased at the next start.
    const handover::TerminationRequest termination;
    QObject::connect(&termination, &handover::TerminationRequest::received, &program, [&program] {
        program.endPaste();
        program.recording().finish(1'000);
    });
    if (started)
        started(program);
    return QApplication::exec();
}

} // namespace clip::app

#include "program.moc"
