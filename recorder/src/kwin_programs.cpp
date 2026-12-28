#include "kwin_programs.hpp"
#include "process.hpp"
#include "x11_program.hpp"

#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusError>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusServiceWatcher>
#include <QDBusVirtualObject>
#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QTimer>

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>

#include <xcb/xcb.h>

namespace clip::recorder {

namespace {

constexpr int callMs = 2'000;
constexpr int loadAttempts = 6;
constexpr qsizetype longestText = 200;

const QString kwin = QStringLiteral("org.kde.KWin");
const QString scriptName = QStringLiteral("clip-source");
const QString reportPath = QStringLiteral("/org/clip/ActiveWindow");
const QString reportInterface = QStringLiteral("org.clip.ActiveWindow");

std::atomic<int> s_connections = 0;

ActivePrograms::Time now()
{
    return std::chrono::steady_clock::now();
}

// It tells nothing but the program and its process: of the title only whether the class is or was the same. A window can
// become that of another program while it is active, as LibreOffice's start window does.
QByteArray scriptFor(const QString& receiver)
{
    return QStringLiteral(R"(const titles = new Map(); // window: its class, if that was its title
function isTitled(w) {
    const id = String(w.internalId), name = String(w.resourceClass).toLowerCase();
    if (name && name === String(w.caption).replace(/ <\d+>$/, "").toLowerCase()) titles.set(id, name);
    return titles.get(id) === name;
}
function report(w) {
    callDBus("%1", "%2", "%3", "Report",
        w ? "window" : "none", w ? String(w.desktopFileName) : "", w ? String(w.resourceClass) : "",
        w ? String(w.skipTaskbar) : "false", w ? String(w.desktopWindow) : "false",
        w ? String(w.pid) : "0", w ? String(isTitled(w)) : "false");
}
function watch(w) {
    const again = () => { if (w === workspace.activeWindow) report(w); };
    let isKnown = isTitled(w);
    w.captionChanged.connect(() => { if (!isKnown && isTitled(w)) { isKnown = true; again(); } });
    [w.desktopFileNameChanged, w.windowClassChanged, w.skipTaskbarChanged].forEach(change => { if (change) change.connect(again); });
}
workspace.windowActivated.connect(report);
report(workspace.activeWindow);
workspace.windowAdded.connect(watch);
workspace.windowRemoved.connect(w => titles.delete(String(w.internalId)));
workspace.windowList().forEach(watch);
)").arg(receiver, reportPath, reportInterface).toUtf8();
}

QString scriptPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + QStringLiteral("/clip/source.js");
}

qint64 parentOf(qint64 pid)
{
    QFile file(QStringLiteral("/proc/%1/stat").arg(pid));
    if (!file.open(QIODevice::ReadOnly))
        return 0;
    const QByteArray line = file.readAll(); // "<pid> (<name>) <state> <parent> ...", and the name may hold anything
    return line.mid(line.lastIndexOf(')') + 2).split(' ').value(1).toLongLong();
}

QDBusMessage scripting(const QString& owner, const QString& method, const QVariantList& values = {})
{
    QDBusMessage call = QDBusMessage::createMethodCall(owner, QStringLiteral("/Scripting"), QStringLiteral("org.kde.kwin.Scripting"), method);
    call.setArguments(values);
    return call;
}

} // namespace

struct KWinPrograms::Shared {
    std::mutex mutex;
    ActivePrograms programs;
    std::atomic<bool> isWorking = false;
    std::function<void(bool)> workingChanged; // never replaced
    bool hasReported = false; // ever
    std::condition_variable reported;
    QString owner; // of KWin's name, if it is the one of this session; else empty
};

class KWinPrograms::Worker : public QDBusVirtualObject {
public:
    struct Answer {
        std::mutex mutex;
        std::condition_variable isThere;
        std::optional<FoundProgram> found;

        void give(const FoundProgram& value)
        {
            {
                const std::scoped_lock lock(mutex);
                found = value;
            }
            isThere.notify_all();
        }
    };

    Worker(qint64 compositorPid, const Times& times, std::shared_ptr<Shared> shared, const QString& busName)
        : m_compositorPid(compositorPid), m_times(times), m_shared(std::move(shared)),
          m_busName(busName), m_bus(busName)
    {
    }
    ~Worker() override
    {
        QFile::remove(scriptPath());
    }

    void begin()
    {
        m_kinds.emplace();
        m_bus = QDBusConnection::connectToBus(QDBusConnection::SessionBus, m_busName);
        if (!m_bus.isConnected() || !m_bus.registerVirtualObject(reportPath, this))
            return giveUp("no connection to the D-Bus session bus");
        auto* const watcher = new QDBusServiceWatcher(kwin, m_bus, QDBusServiceWatcher::WatchForOwnerChange, this);
        connect(watcher, &QDBusServiceWatcher::serviceOwnerChanged, this,
                [this](const QString&, const QString&, const QString& owner) { ownerIs(owner); });
        // Asked after the watching has begun, so no change is missed. Without an owner it is an error.
        call(busCall(QStringLiteral("GetNameOwner"), kwin), [this](const QDBusMessage& reply) {
            if (reply.type() == QDBusMessage::ReplyMessage)
                ownerIs(reply.arguments().value(0).toString());
        });
    }

    void ask(ActivePrograms::Time from, const std::shared_ptr<Answer>& answer)
    {
        const ActivePrograms::Time asked = now();
        QString owner;
        {
            const std::scoped_lock lock(m_shared->mutex);
            owner = m_shared->owner;
        }
        const QDBusMessage ping = QDBusMessage::createMethodCall(owner, QStringLiteral("/"), QStringLiteral("org.freedesktop.DBus.Peer"),
                                                                 QStringLiteral("Ping"));
        // KWin's reports and this answer come over one connection, so with the answer every earlier report is here.
        auto* const watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(ping, m_times.answerMs), this);
        connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher, from, asked, answer] {
            watcher->deleteLater();
            FoundProgram found;
            const char* why = nullptr;
            {
                const std::scoped_lock lock(m_shared->mutex);
                found = m_shared->programs.find(from, now(), &why);
            }
            if (watcher->isError()) {
                found.program.reset();
                why = "KWin did not answer";
            }
            if (m_isTelling) {
                const auto waited = std::chrono::duration_cast<std::chrono::microseconds>(now() - asked).count();
                std::fprintf(stderr, "clip-recorder: source: %s (%s), KWin answered after %.1f ms\n",
                             found.program ? qUtf8Printable(found.program->id) : "unknown", why, static_cast<double>(waited) / 1'000);
            }
            answer->give(found);
        });
    }

    QString introspect(const QString&) const override { return {}; }
    bool handleMessage(const QDBusMessage& message, const QDBusConnection& bus) override
    {
        const ActivePrograms::Time time = now(); // of the arrival, or later
        if (message.type() != QDBusMessage::MethodCallMessage)
            return false;
        if (m_owner.isEmpty() || !m_isOurs || message.service() != m_owner) {
            bus.send(message.createErrorReply(QDBusError::AccessDenied, QStringLiteral("Only KWin may call this.")));
            return true;
        }
        if (message.interface() != reportInterface || message.member() != u"Report" || message.signature() != u"sssssss")
            return false;
        const QVariantList values = message.arguments();
        const auto text = [&](int i) {
            const QString value = values.at(i).toString();
            return value.size() > longestText ? QString() : value;
        };
        WindowReport window{.desktopFile = text(1), .windowClass = text(2), .isHiddenFromTaskbar = text(3) == u"true",
                            .isDesktop = text(4) == u"true", .isWindow = text(0) == u"window", .isNamedAfterTitle = text(6) == u"true"};
        if (window.isWindow) {
            const qint64 pid = text(5).toLongLong();
            window.process = runningProgram(pid > 0 ? pid : processOnX11(window.windowClass));
        }
        if (m_isTellingWindows)
            std::fprintf(stderr, "clip-recorder: window: %s, %s\n", qUtf8Printable(window.desktopFile), qUtf8Printable(namesOf(window).join(u' ')));
        take(time, window);
        if (message.isReplyRequired())
            bus.send(message.createReply());
        return true;
    }

private:
    // KWin knows the process of an X11 window only if the window names it. Its X server always does.
    qint64 processOnX11(const QString& windowClass)
    {
        if (windowClass.isEmpty())
            return 0;
        if (!m_x || xcb_connection_has_error(m_x.get()) != 0)
            m_x.reset(xcb_connect(nullptr, nullptr));
        xcb_connection_t* const x = m_x.get();
        if (xcb_connection_has_error(x) != 0)
            return 0;
        const uint32_t root = xcb_setup_roots_iterator(xcb_get_setup(x)).data->root;
        const auto property = [x](uint32_t window, uint32_t name) {
            const std::unique_ptr<xcb_get_property_reply_t, decltype(&std::free)> reply(
                xcb_get_property_reply(x, xcb_get_property(x, 0, window, name, XCB_ATOM_ANY, 0, 1'024), nullptr), &std::free);
            return reply ? QByteArray(static_cast<const char*>(xcb_get_property_value(reply.get())), xcb_get_property_value_length(reply.get()))
                         : QByteArray();
        };
        const auto windowsIn = [&](QByteArrayView name) {
            const std::unique_ptr<xcb_intern_atom_reply_t, decltype(&std::free)> atom(
                xcb_intern_atom_reply(x, xcb_intern_atom(x, 0, static_cast<uint16_t>(name.size()), name.data()), nullptr), &std::free);
            const QByteArray data = atom ? property(root, atom->atom) : QByteArray();
            QList<uint32_t> windows(data.size() / 4);
            if (!windows.isEmpty())
                std::memcpy(windows.data(), data.constData(), static_cast<std::size_t>(windows.size()) * 4);
            return windows;
        };
        // KWin's own change of the active window may still be on its way, so the class decides.
        QList<uint32_t> windows = windowsIn("_NET_CLIENT_LIST"); // the newest one is the last
        windows += windowsIn("_NET_ACTIVE_WINDOW");
        for (auto window = windows.crbegin(); window != windows.crend(); ++window) {
            const QString its = QString::fromUtf8(property(*window, XCB_ATOM_WM_CLASS).split('\0').value(1));
            if (its.compare(windowClass, Qt::CaseInsensitive) == 0)
                return processOf(x, *window);
        }
        return 0;
    }

    static QDBusMessage busCall(const QString& method, const QString& name)
    {
        QDBusMessage call = QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.DBus"), QStringLiteral("/org/freedesktop/DBus"),
                                                           QStringLiteral("org.freedesktop.DBus"), method);
        call.setArguments({name});
        return call;
    }

    // What follows is left out when KWin has a new owner by then.
    template <class Then>
    void call(const QDBusMessage& message, Then then)
    {
        auto* const watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(message, callMs), this);
        connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher, then, life = m_life] {
            watcher->deleteLater();
            if (life == m_life)
                then(watcher->reply());
        });
    }
    template <class Then>
    void after(int ms, Then then)
    {
        QTimer::singleShot(ms, this, [this, then, life = m_life] {
            if (life == m_life)
                then();
        });
    }

    void ownerIs(const QString& owner)
    {
        if (owner == m_owner)
            return;
        ++m_life;
        m_isOurs = false;
        QFile::remove(scriptPath());
        {
            const std::scoped_lock lock(m_shared->mutex);
            if (!m_owner.isEmpty())
                m_shared->programs.add(now(), ActivePrograms::Kind::Lost);
            m_shared->owner.clear();
        }
        setWorking(false);
        m_owner = owner;
        if (owner.isEmpty())
            return;
        call(busCall(QStringLiteral("GetConnectionUnixProcessID"), owner), [this](const QDBusMessage& reply) {
            const qint64 pid = reply.type() == QDBusMessage::ReplyMessage ? reply.arguments().value(0).toLongLong() : 0;
            // Plasma's kwin_wayland_wrapper opens the display and starts KWin.
            if (pid <= 0 || m_compositorPid <= 0 || (pid != m_compositorPid && parentOf(pid) != m_compositorPid))
                return giveUp("KWin on this bus shows another session");
            m_isOurs = true;
            {
                const std::scoped_lock lock(m_shared->mutex);
                m_shared->owner = m_owner;
            }
            load(true);
        });
    }

    void load(bool mayRepeat)
    {
        // One that a killed recorder has left behind.
        call(scripting(m_owner, QStringLiteral("unloadScript"), {scriptName}), [this, mayRepeat](const QDBusMessage&) {
            QFile file(scriptPath());
            QDir().mkdir(QFileInfo(file).path(), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
            file.remove(); // the permissions count only for a new file
            const QByteArray script = scriptFor(m_bus.baseService());
            if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly, QFile::ReadOwner | QFile::WriteOwner)
                || file.write(script) != script.size() || !file.flush())
                return giveUp("the script for KWin cannot be written");
            loadFile(mayRepeat, loadAttempts);
        });
    }
    void loadFile(bool mayRepeat, int attempts)
    {
        call(scripting(m_owner, QStringLiteral("loadScript"), {scriptPath(), scriptName}), [this, mayRepeat, attempts](const QDBusMessage& reply) {
            bool isNumber = false;
            const int number = reply.arguments().value(0).toInt(&isNumber);
            if (reply.type() != QDBusMessage::ReplyMessage || !isNumber)
                return giveUp("KWin does not load the script");
            if (number >= 0)
                return run(mayRepeat, number);
            if (attempts == 1) // the name is still taken
                return giveUp("KWin does not load the script");
            after(m_times.loadAgainMs, [this, mayRepeat, attempts] { loadFile(mayRepeat, attempts - 1); });
        });
    }
    void run(bool mayRepeat, int number)
    {
        // The answers prove nothing, because the number may belong to another script. Only a report does.
        m_bus.asyncCall(QDBusMessage::createMethodCall(m_owner, QStringLiteral("/Scripting/Script%1").arg(number),
                                                       QStringLiteral("org.kde.kwin.Script"), QStringLiteral("run")), callMs);
        after(m_times.reportMs, [this, mayRepeat] {
            if (m_shared->isWorking)
                return;
            m_bus.asyncCall(scripting(m_owner, QStringLiteral("start")), callMs); // runs every script that does not run yet
            after(m_times.reportMs, [this, mayRepeat] {
                if (m_shared->isWorking)
                    return;
                if (mayRepeat)
                    load(false);
                else
                    giveUp("the script in KWin reports nothing");
            });
        });
    }
    void giveUp(const char* why)
    {
        QFile::remove(scriptPath());
        std::fprintf(stderr, "clip-recorder: copies get no program name: %s\n", why);
    }

    void take(ActivePrograms::Time time, const WindowReport& window)
    {
        const auto [kind, program] = m_kinds->of(window);
        {
            const std::scoped_lock lock(m_shared->mutex);
            m_shared->programs.add(time, kind, program, namesOf(window));
            m_shared->hasReported = true;
        }
        if (setWorking(true))
            QFile::remove(scriptPath());
        m_shared->reported.notify_all(); // last, so that whoever waits can ask KWin
    }

    bool setWorking(bool isWorking) // true if it changes
    {
        if (m_shared->isWorking.exchange(isWorking) == isWorking)
            return false;
        if (m_shared->workingChanged)
            m_shared->workingChanged(isWorking);
        return true;
    }

    const qint64 m_compositorPid;
    const Times m_times;
    const std::shared_ptr<Shared> m_shared;
    const QString m_busName;
    QDBusConnection m_bus;
    const bool m_isTelling = handover::timeFor("sources", 0) != 0; // for checks in real sessions
    const bool m_isTellingWindows = handover::timeFor("windows", 0) != 0;
    std::optional<WindowKinds> m_kinds; // read in the thread
    std::unique_ptr<xcb_connection_t, decltype(&xcb_disconnect)> m_x{nullptr, &xcb_disconnect}; // of the X11 programs under KWin
    QString m_owner; // of KWin's name
    bool m_isOurs = false; // it is the KWin of this session
    int m_life = 0; // counts the owners
};

KWinPrograms::KWinPrograms(qint64 compositorPid, const Times& times, std::function<void(bool)> workingChanged)
    : m_times(times), m_busName(QStringLiteral("clip-source-%1").arg(++s_connections)), m_shared(std::make_shared<Shared>()),
      m_firstReportEnd(now() + std::chrono::milliseconds(times.firstReportMs)),
      m_worker(new Worker(compositorPid, times, m_shared, m_busName))
{
    m_shared->workingChanged = std::move(workingChanged);
    m_worker->moveToThread(&m_thread);
    QObject::connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    m_thread.start();
    QMetaObject::invokeMethod(m_worker, [worker = m_worker] { worker->begin(); }, Qt::QueuedConnection);
}

KWinPrograms::~KWinPrograms()
{
    // First the thread, so that nothing is loaded after the unloading.
    m_thread.quit();
    m_thread.wait();
    // Over the same connection, so KWin gets this after everything the thread has sent.
    if (!m_shared->owner.isEmpty())
        QDBusConnection(m_busName).call(scripting(m_shared->owner, QStringLiteral("unloadScript"), {scriptName}), QDBus::Block, m_times.endMs);
    QDBusConnection::disconnectFromBus(m_busName);
}

bool KWinPrograms::isWorking() const
{
    return m_shared->isWorking;
}

std::function<FoundProgram(FirstReport)> KWinPrograms::ask(ActivePrograms::Time from)
{
    {
        const std::scoped_lock lock(m_shared->mutex);
        if (!m_shared->hasReported && now() < m_firstReportEnd) {
            return [this, from](FirstReport first) {
                if (first == FirstReport::Awaited) {
                    std::unique_lock waiting(m_shared->mutex);
                    m_shared->reported.wait_until(waiting, m_firstReportEnd, [this] { return m_shared->hasReported; });
                }
                return askNow(from)();
            };
        }
    }
    return [find = askNow(from)](FirstReport) { return find(); };
}

std::function<FoundProgram()> KWinPrograms::askNow(ActivePrograms::Time from)
{
    const auto known = [shared = m_shared, from] { // without an answer
        const std::scoped_lock lock(shared->mutex);
        FoundProgram found = shared->programs.find(from, now());
        found.program.reset();
        return found;
    };
    if (!isWorking())
        return known;
    const auto answer = std::make_shared<Worker::Answer>();
    const ActivePrograms::Time end = now() + std::chrono::milliseconds(m_times.answerMs);
    QMetaObject::invokeMethod(m_worker, [worker = m_worker, from, answer] { worker->ask(from, answer); }, Qt::QueuedConnection);
    return [answer, end, known] {
        std::unique_lock lock(answer->mutex);
        if (answer->isThere.wait_until(lock, end, [&] { return answer->found.has_value(); }))
            return *answer->found;
        lock.unlock();
        return known();
    };
}

void KWinPrograms::occupy(std::function<void()> action)
{
    QMetaObject::invokeMethod(m_worker, std::move(action), Qt::QueuedConnection);
}

} // namespace clip::recorder
