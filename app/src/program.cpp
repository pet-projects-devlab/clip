#include "program.hpp"
#include "gnome_desktop.hpp"
#include "history_page.hpp"
#include "hotkey_rules.hpp"
#include "paste_gnome.hpp"
#include "paste_kwin.hpp"
#include "paste_x11.hpp"
#include "offered_entry.hpp"
#include "plain_paste.hpp"
#include "recording_text.hpp"

#include "process.hpp"
#include "version.hpp"

#include <KWindowSystem>
#include <KX11Extras>

#include <QApplication>
#include <QClipboard>
#include <QDBusAbstractAdaptor>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusError>
#include <QDBusMessage>
#include <QLibraryInfo>
#include <QRegularExpression>
#include <QSessionManager>
#include <QThread>
#include <QTimer>
#include <QWindow>

#include <algorithm>
#include <cstdio>
#include <optional>
#include <utility>

#include <fcntl.h>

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

ProgramFiles::Paths pathsFor(const Recording::Settings& settings)
{
    ProgramFiles::Paths paths = ProgramFiles::installed();
    if (!settings.recorder.isEmpty())
        paths.recorder = settings.recorder;
    return paths;
}

Recording::Settings withFiles(Recording::Settings settings, const ProgramFiles& files)
{
    settings.files = &files;
    return settings;
}

const std::pair<ClipApp::Show, const char*> showArguments[] = { // the first one that is there counts
    {ClipApp::Show::Settings, "--settings"}, // because somebody waits for them
    {ClipApp::Show::Quick, "--quick"},
    {ClipApp::Show::PastePlain, "--paste-plain"},
    {ClipApp::Show::Nothing, "--background"},
};

} // namespace

ClipApp::ClipApp(const QString& historyPath, Language language, const Recording::Settings& settings, const QString& settingsPath,
                 std::optional<int> heldRecorder)
    : m_files(pathsFor(settings), ProgramFiles::Times(), heldRecorder.value_or(-1)), m_areFilesRefused(heldRecorder),
      m_systemLanguage(language), m_wording(language),
      m_service(std::make_unique<HistoryService>(historyPath)),
      m_window(std::make_unique<MainWindow>(*m_service, m_scheme, m_wording, [] { return QDateTime::currentDateTime(); },
                                            MainWindow::Timings())),
      m_recording(std::make_unique<Recording>(*m_service, [this] { return isWindowVisible(); }, withFiles(settings, m_files))),
      m_settingsPath(settingsPath)
{
    speak(language);
    m_scheme.followDesktop();
    if (KWindowSystem::isPlatformWayland() && qgetenv("XDG_CURRENT_DESKTOP").split(':').contains("GNOME")) {
        m_gnome = std::make_unique<GnomeDesktop>();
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
        updateHelp();
    });
    connect(&m_window->icons(), &ProgramIcons::entriesRead, m_pasteDesktop.get(), &PasteDesktop::programsKnown);
    m_window->icons().prepare();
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
    connect(m_window.get(), &MainWindow::settingsWanted, this, [this](SettingsPage page) { openSettings({}, page); });
    connect(m_window.get(), &MainWindow::helpWanted, this, &ClipApp::openHelp);
    // While the signal is sent the window is still visible.
    connect(m_window.get(), &MainWindow::closed, this, &ClipApp::windowClosed, Qt::QueuedConnection);
    makeQuick();
}

void ClipApp::windowClosed()
{
    if (!isWindowVisible())
        m_recording->windowClosed();
    if (m_takeOver)
        m_takeOver->look();
}

ClipApp::MadeFor ClipApp::quickSettings() const
{
    const Appearance& appearance = m_scheme.chosen();
    return {m_wording.language(), appearance.quickEntries, appearance.hasRowDetails};
}

void ClipApp::makeQuick()
{
    m_quickMadeFor = quickSettings();
    m_quick = std::make_unique<QuickWindow>(*m_service, m_scheme, m_wording, [] { return QDateTime::currentDateTime(); }, m_window->pictures(),
                                            m_window->files(), m_window->icons(), m_quickMadeFor.entries, QuickWindow::Timings());
    m_quick->pasteWith(*m_pasteDesktop, *m_paste);
    if (m_gnome)
        m_quick->bringWith([this] { return bringOnGnome(*m_quick, true); });
    if (m_settings)
        m_quick->setChoosing(m_settings->general().choosing);
    connect(m_recording.get(), &Recording::saved, m_quick.get(), &QuickWindow::copySaved);
    connect(m_quick.get(), &QuickWindow::historyWanted, m_window.get(), [this](const QString& words) {
        qunsetenv("XDG_ACTIVATION_TOKEN"); // that of the command, which the small window may have left; Clip has the keyboard now
        m_window->showWith(words);
    });
    connect(m_quick.get(), &QuickWindow::closed, this, &ClipApp::windowClosed, Qt::QueuedConnection);
}

void ClipApp::renewQuick()
{
    if (m_quickMadeFor != quickSettings() && !m_quick->isAtWork())
        makeQuick();
}

bool ClipApp::isWindowVisible() const
{
    return (m_window->isVisible() && !m_window->isMinimized()) || (m_quick && m_quick->isVisible());
}

bool ClipApp::isInUse() const
{
    return m_window->isAtWork() || m_quick->isAtWork() || (m_settingsWindow && m_settingsWindow->isVisible())
        || (m_helpWindow && m_helpWindow->isVisible())
        || QApplication::activeModalWidget() || QApplication::activePopupWidget() || m_paste->isBusy() || (m_plain && m_plain->isAtWork())
        || m_recording->isAtWork() || (m_retention && (m_retention->isDeletingAll() || m_retention->isOverwriting()))
        // What Clip offers goes with it. The first question does not see an entry that was offered without the keyboard.
        || QApplication::clipboard()->ownsClipboard() || OfferedEntry::current();
}

void ClipApp::watchForUpdate()
{
    m_takeOver = std::make_unique<TakeOver>(m_files, [this] { return isInUse(); }, m_areFilesRefused);
    connect(m_takeOver.get(), &TakeOver::readyChanged, m_window.get(), [this] { m_window->showUpdate(m_takeOver->isReady()); });
    connect(m_takeOver.get(), &TakeOver::due, this, [this] {
        m_isTakingOver = true;
        endPaste();
        m_recording->handOver(30'000);
    });
    connect(&m_files, &ProgramFiles::changed, this, [this] {
        if (m_files.isRemoved())
            quit();
    });
}

bool ClipApp::isForNext(Show show)
{
    if (m_isTakingOver)
        m_next = show;
    return m_isTakingOver;
}

void ClipApp::endNow()
{
    dropFirst();
    m_takeOver.reset();
    m_isTakingOver = false;
    endPaste();
    m_recording->finish(1'000);
}

ClipApp::~ClipApp()
{
    m_takeOver.reset();
    delete m_helpWindow.data();
    delete m_settingsWindow.data(); // it uses the hotkeys
    m_hotkeys.reset();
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
            applyAppearance(); // before anything is shown
            connect(m_settings.get(), &Settings::changed, this, &ClipApp::applyAppearance);
            m_retention = std::make_unique<Retention>(*m_service, m_recording.get(), *m_settings);
            m_window->attach(*m_retention);
            if (m_settings->damagedFile())
                m_window->showSettingsSetAside(*m_settings->damagedFile());
            sendRules(); // before the recorder can ask
            connect(m_settings.get(), &Settings::changed, this, &ClipApp::sendRules);
            m_recording->start();
            m_tray = std::make_unique<Tray>(*m_recording, m_wording, m_settings->general().hasTray);
            connect(m_tray.get(), &Tray::openWanted, this, &ClipApp::openFromTray);
            connect(m_tray.get(), &Tray::settingsWanted, this, [this] {
                openSettings();
                if (m_settingsWindow)
                    bringForward(*m_settingsWindow);
            });
            connect(m_tray.get(), &Tray::quitWanted, this, &ClipApp::quit);
            m_notification = std::make_unique<TroubleNotification>(*m_recording, *m_window, m_wording, bus);
            connect(m_notification.get(), &TroubleNotification::openWanted, this, &ClipApp::activate);
            applyGeneral();
            connect(m_settings.get(), &Settings::changed, this, &ClipApp::applyGeneral);
            m_hotkeys = Hotkeys::forDesktop(m_wording, m_gnome.get(), *m_settings);
            connect(m_hotkeys.get(), &Hotkeys::pressed, this, &ClipApp::hotkeyPressed);
            m_window->attach(*m_hotkeys);
            connect(m_hotkeys.get(), &Hotkeys::changed, this, &ClipApp::updateHelp);
            connect(m_settings.get(), &Settings::changed, this, &ClipApp::updateHelp); // the language has been changed before
            m_window->openHistory();
            watchForUpdate();
            openFirst(show);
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
    if (isForNext(Show::Window))
        return;
    dropFirst();
    m_window->showFresh();
}

void ClipApp::sendRules()
{
    handover::Rules rules;
    for (const Exclusion& exclusion : m_settings->exclusions())
        rules.excluded << exclusion.ids;
    rules.maxBytes = m_settings->maxCopyBytes();
    m_recording->setRules(rules);
}

void ClipApp::openSettings(const QString& token, std::optional<SettingsPage> page)
{
    if (!m_retention)
        return;
    takeToken(token);
    if (isForNext(Show::Settings))
        return;
    dropFirst();
    m_hotkeys->askAgain();
    if (!m_settingsWindow) {
        const QByteArray desktop = qgetenv("XDG_CURRENT_DESKTOP");
        const bool isWayland = KWindowSystem::isPlatformWayland();
        const GeneralPage::Sources sources{.settings = *m_settings, .autostart = m_autostart, .hotkeys = *m_hotkeys, .recording = m_recording.get(),
                                           .paste = *m_pasteDesktop, .isGnome = desktop.split(':').contains("GNOME"),
                                           .isPlasmaWayland = isWayland && desktop.split(':').contains("KDE"),
                                           .desktop = desktopName(desktop, isWayland)};
        m_settingsWindow = new SettingsWindow(sources, *m_retention, m_window->icons(), m_scheme, m_wording, [] { return QDateTime::currentDateTime(); });
        m_settingsWindow->setAttribute(Qt::WA_DeleteOnClose);
        connect(m_settingsWindow, &SettingsWindow::helpWanted, this, &ClipApp::openHelp);
    }
    if (page)
        m_settingsWindow->showPage(*page);
    showInFront(*m_settingsWindow);
}

void ClipApp::showInFront(QWidget& window)
{
    window.setWindowState(window.windowState() & ~Qt::WindowMinimized);
    window.show();
    if (!bringOnGnome(window, false)) {
        window.raise();
        window.activateWindow();
    }
}

HelpFacts ClipApp::helpFacts() const
{
    const bool isPlasma = qgetenv("XDG_CURRENT_DESKTOP").split(':').contains("KDE");
    const auto keysOf = [this](Function function) { return hotkeyText(m_hotkeys->state(function).works); };
    const Choosing choosing = m_settings->general().choosing;
    const PasteDesktop::Access access = m_pasteDesktop->access();
    return {.desktop = m_gnome               ? HelpDesktop::Gnome
                : isPlasma                       ? HelpDesktop::Plasma
                : KWindowSystem::isPlatformX11() ? HelpDesktop::X11
                                                 : HelpDesktop::Other,
            .quick = keysOf(Function::Quick), .history = keysOf(Function::History),
            .plain = m_gnome ? QString() : keysOf(Function::Plain), .pause = keysOf(Function::Pause),
            .enter = access == PasteDesktop::Access::None || access == PasteDesktop::Access::Refused ? HelpFacts::Enter::CannotPaste
                : choosing.pastes                                                                    ? HelpFacts::Enter::Pastes
                                                                                                     : HelpFacts::Enter::OnlyCopies,
            .hasHotkeys = m_hotkeys->canBeSet(), .leavesFormatting = choosing.isPlain, .maxCopy = megabytes(m_wording, m_settings->maxCopyBytes()),
            .gnomeVersions = gnomeVersions(m_wording), .version = QString::fromLatin1(handover::version)};
}

void ClipApp::updateHelp()
{
    if (m_helpWindow)
        m_helpWindow->setFacts(helpFacts());
}

void ClipApp::openHelp(const QString& part)
{
    if (!m_hotkeys || isForNext(Show::Window)) // the help cannot be asked for at the start
        return;
    dropFirst();
    if (!m_helpWindow) {
        m_helpWindow = new HelpWindow(helpFacts(), m_scheme, m_wording);
        m_helpWindow->setAttribute(Qt::WA_DeleteOnClose);
    }
    if (!part.isEmpty())
        m_helpWindow->showPart(part);
    showInFront(*m_helpWindow);
}

void ClipApp::toggleQuick(const QString& token)
{
    if (!m_quick->isVisible())
        takeToken(token);
    if (isForNext(Show::Quick) || dropFirst() == Show::Quick) // called again before it was there
        return;
    renewQuick(); // it may have been at work when the settings were changed
    m_quick->toggle();
}

void ClipApp::pastePlain()
{
    if (isForNext(Show::PastePlain))
        return;
    dropFirst();
    if (m_plain)
        m_plain->start();
    else
        m_refusal.show(m_wording(m_settings->general().choosing.isPlain ? text::plainByEnterOnGnome : text::plainOnGnome));
}

void ClipApp::endPaste() { m_paste->end(); }

void ClipApp::hotkeyPressed(Function function)
{
    if (function == Function::Quick) {
        toggleQuick();
        return;
    }
    if (function == Function::Plain) {
        pastePlain();
        return;
    }
    if (function == Function::Pause) {
        turnPause();
        return;
    }
    if (isForNext(Show::Window))
        return;
    dropFirst();
    m_window->showFresh();
    if (m_gnome)
        return;
    if (KWindowSystem::isPlatformX11())
        KX11Extras::forceActiveWindow(m_window->winId());
    else
        m_plasmaWindows.activateOwn();
}

void ClipApp::turnPause()
{
    // No window need be open, so the user is told.
    if (m_recording->state() == Recording::State::Unsupported) {
        m_pauseNotice.show(recordingText(*m_recording, m_wording));
        return;
    }
    m_recording->setPaused(!m_recording->isPaused());
    if (m_recording->isPaused())
        m_pauseNotice.show(m_wording(text::recordingPaused));
    else
        m_pauseNotice.show(m_recording->state() == Recording::State::NotWorking ? recordingText(*m_recording, m_wording) : m_wording(text::recordingResumed));
}

void ClipApp::applyAppearance()
{
    const Appearance& appearance = m_settings->appearance();
    const Language language = appearance.language == LanguageChoice::System ? m_systemLanguage
        : appearance.language == LanguageChoice::Russian                    ? Language::Russian
                                                                            : Language::English;
    if (language != m_wording.language())
        speak(language);
    m_scheme.choose(appearance);
    renewQuick();
}

void ClipApp::speak(Language language)
{
    // Qt's own words first, so that they are there when the windows look. Not every system has them.
    QCoreApplication::removeTranslator(&m_ofQt);
    if (language == Language::Russian && m_ofQt.load(QStringLiteral("qtbase_ru"), QLibraryInfo::path(QLibraryInfo::TranslationsPath)))
        QCoreApplication::installTranslator(&m_ofQt);
    m_wording.setLanguage(language);
}

void ClipApp::applyGeneral()
{
    const General general = m_settings->general();
    m_tray->setWanted(general.hasTray);
    m_notification->setTold(!general.hasTray);
    m_window->setChoosing(general.choosing);
    m_quick->setChoosing(general.choosing);
}

// On GNOME only the extension knows the program below and can give a window the keyboard, and it comes a moment later. So
// does the list of the installed programs.
void ClipApp::openFirst(Show show)
{
    m_first = show;
    const auto isPending = [this] { return m_pasteDesktop->access() == PasteDesktop::Access::Pending; };
    if (!m_gnome || !isPending() || show == Show::Nothing) {
        openNow();
        return;
    }
    m_firstWait.setSingleShot(true);
    connect(&m_firstWait, &QTimer::timeout, this, &ClipApp::openNow);
    connect(m_pasteDesktop.get(), &PasteDesktop::changed, &m_firstWait, [this, isPending] {
        if (m_firstWait.isActive() && !isPending())
            m_firstWait.start(0);
    });
    m_firstWait.start(handover::timeFor("first-window", 3'000));
}

void ClipApp::openNow()
{
    switch (dropFirst()) {
    case Show::Window: m_window->showFresh(); break;
    case Show::Quick: m_quick->open(); break;
    case Show::PastePlain: pastePlain(); break; // nothing is known of the present copy, and that is said
    case Show::Settings: openSettings(); break;
    default: break;
    }
}

// Whatever the user does next counts instead.
ClipApp::Show ClipApp::dropFirst()
{
    m_firstWait.stop();
    return std::exchange(m_first, Show::Nothing);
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
    if (isForNext(Show::Window))
        return;
    dropFirst();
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
    dropFirst();
    m_takeOver.reset();
    m_isTakingOver = false;
    m_paste->end(); // no key stays down
    if (m_tray)
        m_tray->hide();
    if (m_settingsWindow)
        m_settingsWindow->close();
    if (m_helpWindow)
        m_helpWindow->close();
    m_window->close();
    m_quick->dismiss();
    m_recording->finish(5'000);
}

namespace {

// The running version keeps the file of its recorder when a new one could not be started: "--stay=<number of the open file>",
// or -1 if there was none.
std::optional<int> heldRecorder(const QStringList& arguments)
{
    const QString name = QStringLiteral("--stay=");
    const qsizetype at = arguments.indexOf(QRegularExpression(QRegularExpression::escape(name) + "-?\\d+"));
    if (at < 0)
        return std::nullopt;
    const int file = arguments.at(at).sliced(name.size()).toInt();
    // Only for this program, not for those that it starts.
    return file >= 0 && ::fcntl(file, F_SETFD, FD_CLOEXEC) == 0 ? file : -1;
}

int runInApplication(const std::function<void(ClipApp&)>& started, std::optional<Successor>& successor)
{
    const QStringList arguments = QApplication::arguments();
    const auto* wanted = std::ranges::find_if(showArguments, [&](const auto& pair) { return arguments.contains(QLatin1StringView(pair.second)); });
    const ClipApp::Show show = wanted == std::end(showArguments) ? ClipApp::Show::Window : wanted->first;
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

    Recording::Settings settings;
    settings.isSessionStart = show == ClipApp::Show::Nothing && qgetenv("XDG_CURRENT_DESKTOP").split(':').contains("KDE");
    settings.isAfterUpdate = arguments.contains(QStringLiteral("--after-update"));
    ClipApp program(defaultHistoryPath(), language, settings, defaultSettingsPath(), heldRecorder(arguments));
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
    QObject::connect(&termination, &handover::TerminationRequest::received, &program, &ClipApp::endNow);
    if (started)
        started(program);
    const int result = QApplication::exec();
    QCoreApplication::processEvents(); // the session may have ended at the last moment
    if (program.isTakingOver()) {
        const auto* next = std::ranges::find(showArguments, program.next(), &std::pair<ClipApp::Show, const char*>::first);
        successor.emplace(program.files(), next == std::end(showArguments) ? QByteArray() : QByteArray(next->second));
    }
    return result;
}

} // namespace

int runClip(int argc, char** argv, const std::function<void(ClipApp&)>& started)
{
    handover::setProcessName("clip");
    std::optional<Successor> successor;
    {
        const QApplication app(argc, argv);
        const int result = runInApplication(started, successor);
        if (!successor)
            return result;
    }
    // Nothing of this version is left: no socket, no name on the bus, no open history.
    successor->run();
    return 1;
}

} // namespace clip::app

#include "program.moc"
