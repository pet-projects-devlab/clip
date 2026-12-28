#include "paste_kwin.hpp"

#include <QCoreApplication>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>

#include <linux/input-event-codes.h>

#include <array>
#include <memory>
#include <utility>

namespace clip::app {

quint32 codeOf(PasteKey key)
{
    switch (key) {
    case PasteKey::Ctrl: return KEY_LEFTCTRL;
    case PasteKey::Shift: return KEY_RIGHTSHIFT; // left Ctrl with left Shift often switches the layout
    case PasteKey::V: return KEY_V;
    case PasteKey::Insert: return KEY_INSERT;
    }
    return 0;
}

namespace {

constexpr int activeMs = 500; // until KWin has to tell the active window

QKeyCombination combinationOf(PasteKeys keys)
{
    switch (keys) {
    case PasteKeys::CtrlV: return Qt::CTRL | Qt::Key_V;
    case PasteKeys::CtrlShiftV: return Qt::CTRL | Qt::SHIFT | Qt::Key_V;
    case PasteKeys::CtrlShiftInsert: return Qt::CTRL | Qt::SHIFT | Qt::Key_Insert;
    }
    return {};
}

} // namespace

PasteKWin::PasteKWin(PlasmaWindows& windows, Entries entries) : m_windows(windows), m_entries(std::move(entries))
{
    connect(&m_windows, &PlasmaWindows::changed, this, [this] {
        noteLastUsed();
        emit changed();
    });
    noteLastUsed();
}

PasteKWin::~PasteKWin() { cancel(); }

PasteDesktop::Access PasteKWin::access() const
{
    switch (m_windows.access()) {
    case PlasmaWindows::Access::Pending: return Access::Pending;
    case PlasmaWindows::Access::Ready: return m_entries() ? Access::Ready : Access::Pending;
    case PlasmaWindows::Access::Refused: return Access::Refused;
    case PlasmaWindows::Access::None: break;
    }
    return Access::None;
}

std::optional<Target> PasteKWin::targetOf(const PlasmaWindows::Window& window) const
{
    if (access() != Access::Ready || window.pid == QCoreApplication::applicationPid())
        return std::nullopt;
    const PasteRule rule = ruleFor(window.appId, {}, window.isSkippedByTaskbar, *m_entries());
    if (rule.kind == PasteRule::Kind::Refused)
        return std::nullopt;
    return Target{window.id, window.appId, {}, rule.name, window.pid, rule.keys, rule.canPaste()};
}

std::optional<Target> PasteKWin::active() const
{
    const auto window = m_windows.active();
    return window ? targetOf(*window) : std::nullopt;
}

void PasteKWin::askActive(std::function<void(std::optional<Target>)> answer)
{
    if (access() != Access::Ready) {
        answer(std::nullopt);
        return;
    }
    const auto once = [this, answer = std::move(answer), isAnswered = std::make_shared<bool>(false)](bool isInTime) {
        if (!std::exchange(*isAnswered, true))
            answer(isInTime ? active() : std::nullopt);
    };
    QTimer::singleShot(activeMs, this, [once] { once(false); });
    m_windows.askModifiers([once](const QSet<PlasmaWindows::Modifier>&) { once(true); });
}

void PasteKWin::noteLastUsed()
{
    const auto window = m_windows.active();
    if (!window || window->pid == QCoreApplication::applicationPid())
        return;
    if (!m_entries()) {
        if (m_unjudged.isEmpty() || m_unjudged.last() != window->id)
            m_unjudged << window->id;
    } else if (targetOf(*window)) {
        m_lastUsed = window->id;
    }
}

void PasteKWin::programsKnown()
{
    for (const QByteArray& id : std::exchange(m_unjudged, {})) {
        if (const auto window = m_windows.find(id); window && targetOf(*window))
            m_lastUsed = id;
    }
    emit changed();
}

std::optional<Target> PasteKWin::lastUsed() const
{
    const auto window = m_windows.find(m_lastUsed);
    return window && !window->isMinimised ? targetOf(*window) : std::nullopt;
}

void PasteKWin::activate(const Target& target) { m_windows.activate(target.window); }

void PasteKWin::askReleased(std::function<void(bool)> answer)
{
    m_windows.askModifiers([answer = std::move(answer)](const QSet<PlasmaWindows::Modifier>& down) { answer(down.isEmpty()); });
}

// A key that Clip sends would call the global shortcut, too. KGlobalAccel's own function waits for the answer.
void askGlobalShortcut(PasteKeys keys, QObject* context, std::function<void(bool)> answer)
{
    QDBusMessage call = QDBusMessage::createMethodCall(QStringLiteral("org.kde.kglobalaccel"), QStringLiteral("/kglobalaccel"),
                                                       QStringLiteral("org.kde.KGlobalAccel"), QStringLiteral("globalShortcutsByKey"));
    call.setAutoStartService(false);
    QDBusArgument sequence; // as KGlobalAccel writes a key sequence: always four numbers
    sequence.beginStructure();
    sequence.beginArray(QMetaType::fromType<int>());
    for (const int key : std::array{combinationOf(keys).toCombined(), 0, 0, 0})
        sequence << key;
    sequence.endArray();
    sequence.endStructure();
    QDBusArgument equal;
    equal.beginStructure();
    equal << 0;
    equal.endStructure();
    call << QVariant::fromValue(sequence) << QVariant::fromValue(equal);
    auto* watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(call), context);
    QObject::connect(watcher, &QDBusPendingCallWatcher::finished, context, [watcher, answer = std::move(answer)] {
        watcher->deleteLater();
        bool isTaken = false;
        if (const QDBusMessage reply = watcher->reply(); reply.type() == QDBusMessage::ReplyMessage && !reply.arguments().isEmpty()) {
            const auto shortcuts = reply.arguments().constFirst().value<QDBusArgument>();
            if (shortcuts.currentType() == QDBusArgument::ArrayType) {
                shortcuts.beginArray();
                isTaken = !shortcuts.atEnd();
                shortcuts.endArray(); // else Qt never frees the outer reader
            }
        }
        answer(isTaken); // without the service there are no global shortcuts
    });
}

void PasteKWin::askTaken(PasteKeys keys, std::function<void(bool)> answer) { askGlobalShortcut(keys, this, std::move(answer)); }

void PasteKWin::check(const Target& target, const QSet<PasteKey>& own, std::function<void(Check)> answer)
{
    m_windows.askModifiers([this, target, own, answer = std::move(answer)](QSet<PlasmaWindows::Modifier> down) {
        if (own.contains(PasteKey::Ctrl))
            down.remove(PlasmaWindows::Modifier::Ctrl);
        if (own.contains(PasteKey::Shift))
            down.remove(PlasmaWindows::Modifier::Shift);
        const auto window = m_windows.active();
        answer({window && window->id == target.window, ownsClipboard(), !down.isEmpty()});
    });
}

void PasteKWin::press(PasteKey key) { m_windows.setKey(codeOf(key), true); }
void PasteKWin::release(PasteKey key) { m_windows.setKey(codeOf(key), false); }

} // namespace clip::app
