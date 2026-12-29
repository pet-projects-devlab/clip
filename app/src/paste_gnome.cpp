#include "paste_gnome.hpp"
#include "offered_entry.hpp"

#include <QClipboard>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <cstdio>
#include <utility>

namespace clip::app {

namespace {

constexpr int afterMs = 2'000; // the extension may need so much longer than it is given for beginning
constexpr qint64 mostMs = 3'000; // it refuses to be given more
constexpr int upMs = 150; // all keys are, so long after the last one was pressed
constexpr int brokenMs = 1'000; // after the end of the connection the target may still ask
constexpr qint64 proofMs = 150; // from the last key; a late reader is later, or it is known
constexpr qint64 observedMs = LateReaders::observationMs - proofMs; // from the offering to the last key: until then somebody late has been seen
constexpr qint64 meantMs = 10'000; // from the keys, until a request means nothing any more

const char* nameOf(TargetPipes::Look look)
{
    switch (look) {
    case TargetPipes::Look::New: return "new pipe";
    case TargetPipes::Look::None: return "no new pipe";
    case TargetPipes::Look::Unreadable: break;
    }
    return "unreadable";
}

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
        : word == u"unsure" ? Sent::Result::Unsure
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
    connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, this, &PasteGnome::entryOffered);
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
    // The class of a window can be its title. It helps to find the program, and goes no further.
    const QString name = m_entries()->find(window.program, window.windowClass) ? rule.name : window.program.isEmpty() ? QString() : ruleFor(window.program, {}, false, *m_entries()).name;
    return Target{QByteArray::number(window.number), window.program, {}, name, window.pid, rule.keys, rule.canPaste()};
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
    noteKeyboard();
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
        connectionBroken();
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
        if (isStill() && !m_sending)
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
    const auto window = m_windows.constFind(target.window.toULongLong());
    const bool isX11 = window != m_windows.cend() && window->isX11;
    if (isX11)
        m_late.ambiguous();
    else
        m_pipes.prepare(target.pid);
    // Asked after the preparation, which can take a while. The extension checks window, clipboard and keys after it, too.
    const qint64 leftMs = std::min(end.remainingTime(), mostMs);
    if (leftMs <= 0 || !m_desktop.isConnected()) {
        finish(Sent::Result::NotSent);
        return;
    }
    m_sending = Sending{target, isX11};
    noteKeyboard();
    m_sending->since = monotonicNow();
    m_isRequested = true;
    m_call = m_desktop.call(QStringLiteral("Paste"), {target.window.toULongLong(), wordOf(keys), static_cast<uint>(leftMs)}, static_cast<int>(leftMs) + afterMs,
                   [that = QPointer(this), run = m_run](const QDBusMessage& answer) {
        if (!that || run != that->m_run || !that->m_desktop.isConnected())
            return; // the end of the connection has been told before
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

// Something large is about to be handed over. It goes through GNOME Shell, which stands still while a slow program reads;
// so the keys have to be up before.
void PasteGnome::releaseEarly()
{
    const QDeadlineTimer end(upMs);
    while (m_isRequested && m_call && !m_call->isFinished() && !end.hasExpired())
        QThread::msleep(2);
}

void PasteGnome::cancel()
{
    m_sending.reset();
    ++m_run;
    m_done = {};
    if (std::exchange(m_isRequested, false))
        m_desktop.call(QStringLiteral("Cancel"), {}, afterMs, [](const QDBusMessage&) {});
}

// Nobody says any more whether the keys were pressed, and in which window. Only the target itself can prove it, and only
// if no other window had the keyboard: that could be one of the same program.
void PasteGnome::connectionBroken()
{
    m_isRequested = false;
    const auto done = [this] { finish(m_sending->hasLeft ? Sent::Result::Unsure : Sent::Result::Done, m_sending->since); };
    if (m_sending->hasAsked) {
        done();
        return;
    }
    QTimer::singleShot(brokenMs, this, [this, done, run = m_run] {
        if (run != m_run)
            return;
        m_sending->hasAsked ? done() : finish(Sent::Result::NotSent);
    });
}

// Whatever is on the clipboard now. Connected before the paste connects to the same entry, so requested() comes first.
void PasteGnome::entryOffered()
{
    const OfferedEntry* const entry = OfferedEntry::current();
    if (entry && entry == m_entry)
        return;
    m_entry = entry;
    if (!entry) {
        if (std::exchange(m_isOffering, false))
            m_late.lost(monotonicNow() / 1'000);
        return;
    }
    m_isOffering = true;
    m_offeredAt = monotonicNow();
    m_isFiles = entry->hasUrls();
    m_late.offered(m_offeredAt / 1'000, m_isFiles);
    connect(entry, &OfferedEntry::asked, this, [this](qint64, bool isForFiles) { requested(isForFiles); }, Qt::DirectConnection);
}

void PasteGnome::requested(bool isForFiles)
{
    m_found = find();
    if (m_found == ReaderIs::Unproved)
        m_late.ambiguous();
    m_late.request(monotonicNow() / 1'000, m_found == ReaderIs::Target, isForFiles);
    if (m_sending && m_found == ReaderIs::Target)
        m_sending->hasAsked = true;
    if (handover::timeFor("log", 0) != 0)
        std::fprintf(stderr, "clip: asked for %s %lld ms after the offering by %s, late readers: %d, late readers of files: %d\n", isForFiles ? "files" : "data", static_cast<long long>((monotonicNow() - m_offeredAt) / 1'000),
                     m_found == ReaderIs::Target ? "the target" : m_found == ReaderIs::Other ? "another one" : "somebody",
                     static_cast<int>(m_late.state(monotonicNow() / 1'000)), static_cast<int>(m_late.state(monotonicNow() / 1'000, true)));
}

void PasteGnome::noteKeyboard()
{
    if (!m_sending)
        return;
    if (m_active == m_sending->target.window.toULongLong())
        m_sending->isThere = true;
    else if (m_sending->isThere)
        m_sending->hasLeft = true;
}

bool PasteGnome::hasLeftTarget() const { return m_sending && m_sending->hasLeft; }

ReaderIs PasteGnome::reader()
{
    if (!m_found)
        requested(false);
    return *std::exchange(m_found, std::nullopt);
}

ReaderIs PasteGnome::find()
{
    if (!m_sending || monotonicNow() > m_sending->since + meantMs * 1'000)
        return ReaderIs::Other;
    if (m_sending->isX11)
        return ReaderIs::Unproved;
    // Which window has the keyboard by now says nothing: the request can be on its way while the keyboard moves. The
    // extension says whether V went to the target.
    QElapsedTimer clock;
    clock.start();
    const TargetPipes::Look look = m_pipes.look();
    const QString program = m_sending->target.program.isEmpty() ? QStringLiteral("a program without a desktop entry") : m_sending->target.program;
    if (handover::timeFor("log", 0) != 0)
        std::fprintf(stderr, "clip: look into %s: %s, %lld us\n", qUtf8Printable(program), nameOf(look), static_cast<long long>(clock.nsecsElapsed() / 1'000));
    switch (look) {
    case TargetPipes::Look::New: return ReaderIs::Target;
    case TargetPipes::Look::None: return ReaderIs::Other;
    case TargetPipes::Look::Unreadable: break;
    }
    if (!m_unreadable.contains(program)) {
        m_unreadable << program;
        std::fprintf(stderr, "clip: paste into %s: its open files cannot be read\n", qUtf8Printable(program));
    }
    return ReaderIs::Unproved;
}

bool PasteGnome::isProvedByTime(qint64 askedAt, qint64 pressedAt) const
{
    return askedAt <= pressedAt + proofMs * 1'000 && pressedAt <= m_offeredAt + observedMs * 1'000
        && m_late.state(monotonicNow() / 1'000, m_isFiles) == LateReaders::State::Nobody;
}

} // namespace clip::app
