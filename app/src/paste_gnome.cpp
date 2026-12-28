#include "paste_gnome.hpp"
#include "offered_entry.hpp"

#include <QCoreApplication>
#include <QTimer>

#include <algorithm>
#include <utility>

namespace clip::app {

namespace {

constexpr int afterMs = 2'000; // the extension may need so much longer than it is given for beginning
constexpr qint64 mostMs = 3'000; // it refuses to be given more

QString wordOf(PasteKeys keys)
{
    switch (keys) {
    case PasteKeys::CtrlV: return QStringLiteral("ctrl-v");
    case PasteKeys::CtrlShiftV: return QStringLiteral("ctrl-shift-v");
    case PasteKeys::CtrlShiftInsert: return QStringLiteral("ctrl-shift-insert");
    }
    return {};
}

Sent::Result resultOf(const QString& word)
{
    return word == u"sent" ? Sent::Result::Done
        : word == u"clipboard" ? Sent::Result::ClipboardLost
        : word == u"taken" ? Sent::Result::KeyTaken
                           : Sent::Result::NotSent;
}

} // namespace

PasteGnome::PasteGnome(GnomeDesktop& desktop, Entries entries, const Timings& timings, Desktop ask)
    : m_desktop(desktop), m_entries(std::move(entries)), m_timings(timings), m_ask(std::move(ask))
{
    connect(&desktop, &GnomeDesktop::connected, this, &PasteDesktop::changed);
    connect(&desktop, &GnomeDesktop::disconnected, this, &PasteGnome::forget);
    connect(&desktop, &GnomeDesktop::windowActive, this, &PasteGnome::windowActive);
    connect(&desktop, &GnomeDesktop::windowGone, this, &PasteGnome::windowGone);
    QTimer::singleShot(m_timings.startMs, this, [this] {
        m_isStarting = false;
        emit changed();
    });
}

PasteGnome::~PasteGnome() { cancel(); }

PasteDesktop::Access PasteGnome::access() const
{
    if (!m_desktop.isConnected())
        return m_isStarting ? Access::Pending : Access::None;
    return m_entries() ? Access::Ready : Access::Pending;
}

std::optional<Target> PasteGnome::targetOf(const ShellWindow& window) const
{
    if (window.number == 0 || access() != Access::Ready || window.pid == QCoreApplication::applicationPid())
        return std::nullopt;
    const PasteRule rule = ruleFor(window.program, window.windowClass, window.isSkippedByTaskbar, *m_entries());
    if (rule.kind == PasteRule::Kind::Refused)
        return std::nullopt;
    return Target{QByteArray::number(window.number), window.program, window.windowClass, rule.name, window.pid, rule.keys, rule.canPaste()};
}

std::optional<Target> PasteGnome::targetOf(quint64 number) const
{
    return targetOf(m_windows.value(number));
}

std::optional<Target> PasteGnome::active() const { return targetOf(m_active); }
std::optional<Target> PasteGnome::lastUsed() const { return targetOf(m_lastUsed); }

// The extension will tell when it goes.
void PasteGnome::note(const ShellWindow& window)
{
    if (window.number != 0)
        m_windows[window.number] = window;
}

void PasteGnome::askActive(std::function<void(std::optional<Target>)> answer)
{
    if (const auto& window = m_desktop.pressedOver()) {
        note(*window);
        answer(targetOf(*window));
        return;
    }
    if (access() != Access::Ready) {
        answer(std::nullopt);
        return;
    }
    m_desktop.askActive(m_timings.activeMs, [that = QPointer(this), answer = std::move(answer)](const std::optional<ShellWindow>& window) {
        if (that && window)
            that->note(*window);
        answer(that && window ? that->targetOf(*window) : std::nullopt);
    });
}

void PasteGnome::windowActive(const ShellWindow& window)
{
    note(window);
    m_active = window.number;
    if (window.number != 0 && window.pid != QCoreApplication::applicationPid()) {
        if (!m_entries()) {
            m_unjudged.removeOne(window.number);
            m_unjudged << window.number;
        } else if (targetOf(window)) {
            m_lastUsed = window.number;
        }
    }
    emit changed();
}

void PasteGnome::windowGone(quint64 number)
{
    m_windows.remove(number);
    if (m_active == number)
        m_active = 0;
    if (m_lastUsed == number)
        m_lastUsed = 0;
    emit changed();
}

void PasteGnome::programsKnown()
{
    for (const quint64 number : std::exchange(m_unjudged, {})) {
        if (targetOf(number))
            m_lastUsed = number;
    }
    emit changed();
}

void PasteGnome::forget()
{
    m_windows.clear();
    m_unjudged.clear();
    m_active = m_lastUsed = 0;
    if (m_isRequested)
        finish(Sent::Result::NotSent);
    emit changed();
}

// Held keys are the extension's business. What the desktop had to say before comes first all the same.
void PasteGnome::askReleased(std::function<void(bool)> answer)
{
    if (!m_ask.ask([answer] { answer(true); }))
        answer(true);
}

void PasteGnome::send(const Target& target, PasteKeys keys, QDeadlineTimer end, std::function<void(Sent)> done)
{
    cancel();
    m_done = std::move(done);
    const auto isStill = [that = QPointer(this), run = m_run] { return that && run == that->m_run; };
    QTimer::singleShot(m_ask.limitMs, this, [this, isStill] {
        if (isStill() && !m_isRequested)
            finish(Sent::Result::NotSent);
    });
    // The request goes another way than the clipboard and could be there first. Then the mark of the entry before would
    // be taken for that of this one.
    const bool isAsked = m_ask.ask([this, isStill, target, keys, end, entry = QPointer(OfferedEntry::current())] {
        if (!isStill())
            return;
        if (!entry || OfferedEntry::current() != entry.data())
            finish(Sent::Result::ClipboardLost);
        else
            request(target, keys, end);
    });
    if (!isAsked && isStill())
        finish(Sent::Result::NotSent);
}

void PasteGnome::request(const Target& target, PasteKeys keys, QDeadlineTimer end)
{
    const qint64 leftMs = std::min(end.remainingTime(), mostMs);
    if (leftMs <= 0) {
        finish(Sent::Result::NotSent);
        return;
    }
    m_isRequested = true;
    m_desktop.call(QStringLiteral("Paste"), {target.window.toULongLong(), wordOf(keys), static_cast<uint>(leftMs)}, static_cast<int>(leftMs) + afterMs,
                   [that = QPointer(this), run = m_run](const QDBusMessage& answer) {
        if (!that || run != that->m_run)
            return;
        if (answer.type() != QDBusMessage::ReplyMessage) {
            that->finish(Sent::Result::NotSent);
            return;
        }
        that->finish(resultOf(answer.arguments().value(0).toString()), answer.arguments().value(1).toLongLong());
    });
}

void PasteGnome::finish(Sent::Result result, qint64 pressedAt)
{
    ++m_run;
    m_isRequested = false;
    if (const auto done = std::exchange(m_done, {}))
        done({result, pressedAt});
}

void PasteGnome::cancel()
{
    ++m_run;
    m_done = {};
    if (std::exchange(m_isRequested, false))
        m_desktop.call(QStringLiteral("Cancel"), {}, afterMs, [](const QDBusMessage&) {});
}

ReaderIs PasteGnome::reader() { return ReaderIs::Target; }

bool PasteGnome::isProvedByTime(qint64, qint64) const { return false; }

} // namespace clip::app
