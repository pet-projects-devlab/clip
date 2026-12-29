#include "kgui_source.hpp"
#include "format_names.hpp"
#include "process.hpp"
#include "wayland_access.hpp"

#include <KSystemClipboard>

#include <QAbstractNativeEventFilter>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QGuiApplication>
#include <QMimeData>
#include <QTimer>

#include <wayland-client.h>
#include <xcb/xcb.h>

#include <cstdlib>
#include <list>
#include <typeinfo>

#include <sys/socket.h>
#include <sys/stat.h>

namespace clip::recorder {

namespace {

// KGuiAddons and Qt give up after 1 s and 5 s without data and then return nothing, as for empty data.
constexpr qint64 silenceOnWayland = 900;
constexpr qint64 silenceOnX11 = 4'500;
constexpr int presentMs = 300;
constexpr int catchUpMs = 500; // the X server answers at once, unless it stands still

using handover::waylandConnection;

// Tells one connection from the next. After a crash of KWin Qt connects again, perhaps at the same address in memory.
quint64 socketOf(wl_display* display)
{
    struct stat info {};
    return display && ::fstat(wl_display_get_fd(display), &info) == 0 ? info.st_ino : 0;
}

// Wayland tells the present content like a change. It must not be taken for one: it may have been kept out before, and
// nobody knows who copied it. The first round trip asks for the clipboard, the second one brings its content. Newer
// versions of KGuiAddons tell it a moment later. Nothing is told of an empty clipboard.
void passPresentContent(KSystemClipboard& clipboard, wl_display* display)
{
    bool isTold = false;
    QEventLoop loop;
    const auto connection = QObject::connect(&clipboard, &KSystemClipboard::changed, &loop, [&](QClipboard::Mode mode) {
        isTold = isTold || mode == QClipboard::Clipboard;
        if (isTold)
            loop.quit();
    });
    for (int i = 0; i < 2; ++i)
        wl_display_roundtrip(display);
    if (!isTold) {
        QTimer::singleShot(presentMs, &loop, &QEventLoop::quit);
        loop.exec(QEventLoop::ExcludeUserInputEvents);
    }
    QObject::disconnect(connection);
}

// The process that opened the display; 0 if that cannot be told.
qint64 compositorOf(wl_display* display)
{
    ucred peer{};
    socklen_t size = sizeof peer;
    if (::getsockopt(wl_display_get_fd(display), SOL_SOCKET, SO_PEERCRED, &peer, &size) != 0)
        peer.pid = 0;
    return handover::timeFor("compositor", peer.pid); // the tests can name another one
}

} // namespace

// Whether the change that Qt handles now left an owner. Qt does not tell, and the owner may be another one by now.
class KguiSource::OwnerWatch : public QAbstractNativeEventFilter {
public:
    OwnerWatch()
    {
        const std::unique_ptr<xcb_query_extension_reply_t, decltype(&std::free)> xfixes(
            xcb_query_extension_reply(m_display, xcb_query_extension(m_display, 6, "XFIXES"), nullptr), &std::free);
        m_selectionEvent = xfixes && xfixes->present ? xfixes->first_event : 0;
        qApp->installNativeEventFilter(this);

        m_window = xcb_generate_id(m_display);
        const xcb_window_t root = xcb_setup_roots_iterator(xcb_get_setup(m_display)).data->root;
        xcb_create_window(m_display, XCB_COPY_FROM_PARENT, m_window, root, 0, 0, 1, 1, 0, XCB_WINDOW_CLASS_INPUT_ONLY,
                          XCB_COPY_FROM_PARENT, 0, nullptr);
    }

    // Returns when Qt has handled everything that the X server had to say until now: this program sends an event to
    // itself and waits for it. An answer to a question would overtake what Qt has not taken over yet. False if it does
    // not come.
    bool catchUp()
    {
        xcb_client_message_event_t event{};
        event.response_type = XCB_CLIENT_MESSAGE;
        event.format = 32;
        event.window = m_window;
        event.type = XCB_ATOM_INTEGER;
        event.data.data32[0] = ++m_sent;
        xcb_send_event(m_display, 0, m_window, XCB_EVENT_MASK_NO_EVENT, reinterpret_cast<const char*>(&event));
        xcb_flush(m_display);
        QEventLoop loop;
        m_wait = &loop;
        QTimer::singleShot(catchUpMs, &loop, &QEventLoop::quit);
        if (m_received != m_sent)
            loop.exec();
        m_wait = nullptr;
        return m_received == m_sent;
    }

    bool hasOwner() const { return !m_owner || *m_owner != XCB_NONE; } // not known yet: Qt told of a change
    uint32_t owner() const { return m_owner.value_or(XCB_NONE); }
    uint32_t changedAt() const { return m_changedAt; }

    bool nativeEventFilter(const QByteArray&, void* message, qintptr*) override
    {
        struct SelectionEvent { // of the XFixes protocol
            uint8_t type, subtype;
            uint16_t sequence;
            uint32_t window, owner, selection, time, selectionTime;
        };
        const auto* event = static_cast<const SelectionEvent*>(message);
        if ((event->type & 0x7f) == XCB_CLIENT_MESSAGE) {
            const auto* own = static_cast<const xcb_client_message_event_t*>(message);
            if (own->window != m_window)
                return false;
            m_received = own->data.data32[0];
            if (m_wait && m_received == m_sent)
                m_wait->quit();
            return true;
        }
        if (m_selectionEvent != 0 && (event->type & 0x7f) == m_selectionEvent) {
            m_owner = event->owner;
            m_changedAt = event->time;
        }
        return false;
    }

private:
    xcb_connection_t* const m_display = qApp->nativeInterface<QNativeInterface::QX11Application>()->connection();
    xcb_window_t m_window = XCB_NONE; // to send something to
    uint32_t m_sent = 0;
    uint32_t m_received = 0;
    QEventLoop* m_wait = nullptr;
    uint8_t m_selectionEvent = 0;
    std::optional<uint32_t> m_owner;
    uint32_t m_changedAt = 0;
};

// Since when a change may have been made that is received now. Changes wait as long as the reader is busy. So a reading's
// beginning is kept until the compositor has answered a question from after it: then all changes from before are here.
class KguiSource::ReadingTimes {
public:
    using Time = ActivePrograms::Time;

    explicit ReadingTimes(wl_display* display) : m_display(display), m_socket(socketOf(display)) {}
    ~ReadingTimes()
    {
        for (const Question& question : m_questions)
            wl_callback_destroy(question.callback);
    }
    ReadingTimes(const ReadingTimes&) = delete;
    ReadingTimes& operator=(const ReadingTimes&) = delete;

    // The answers of a connection that has ended never come, and nothing of it may be touched any more. Its few bytes are lost.
    void useCurrentConnection()
    {
        wl_display* const display = waylandConnection();
        const quint64 socket = socketOf(display);
        if (!display || socket == m_socket)
            return;
        m_display = display;
        m_socket = socket;
        m_questions.clear();
        m_beginning.reset();
    }

    Time from() const { return m_beginning.value_or(std::chrono::steady_clock::now()); }

    void begin()
    {
        const Time now = std::chrono::steady_clock::now();
        m_beginning = m_beginning.value_or(now);
        for (Question& question : m_questions)
            question.next = question.next.value_or(now);
    }
    void end()
    {
        Question& question = m_questions.emplace_back(this, wl_display_sync(m_display));
        static constexpr wl_callback_listener listener{&ReadingTimes::answered};
        wl_callback_add_listener(question.callback, &listener, &question);
        wl_display_flush(m_display);
    }

private:
    struct Question {
        ReadingTimes* times;
        wl_callback* callback;
        std::optional<Time> next; // when the first reading after it began
    };

    static void answered(void* data, wl_callback* callback, uint32_t)
    {
        const Question& question = *static_cast<const Question*>(data);
        ReadingTimes& times = *question.times;
        times.m_beginning = question.next;
        wl_callback_destroy(callback);
        times.m_questions.remove_if([&](const Question& other) { return &other == &question; });
    }

    wl_display* m_display;
    quint64 m_socket;
    std::optional<Time> m_beginning;
    std::list<Question> m_questions; // without an answer yet
};

KguiSource::KguiSource(QObject* parent)
    : QObject(parent), m_clipboard(KSystemClipboard::instance()), m_isX11(QGuiApplication::platformName() == u"xcb")
{
    if (m_isX11) {
        m_ownerWatch = std::make_unique<OwnerWatch>();
        m_x11Programs = std::make_unique<X11Programs>(qApp->nativeInterface<QNativeInterface::QX11Application>()->connection());
        m_x11Programs->watch();
    } else {
        wl_display* const display = waylandConnection();
        if (display)
            passPresentContent(*m_clipboard, display);
        m_x11Mark = std::make_unique<X11Mark>();
        m_x11Change = m_changes; // who copied the present content cannot be known
        if (display) {
            m_readingTimes = std::make_unique<ReadingTimes>(display);
            KWinPrograms::Times times;
            times.firstReportMs = handover::timeFor("firstreport", times.firstReportMs);
            m_programs = std::make_unique<KWinPrograms>(compositorOf(display), times, [this](bool) { reportNaming(); });
        } else {
            std::fprintf(stderr, "clip-recorder: copies get no program name: built for another version of Qt\n");
        }
    }
    connect(m_clipboard, &KSystemClipboard::changed, this, [this](QClipboard::Mode mode) {
        if (mode != QClipboard::Clipboard)
            return;
        if (m_readingTimes)
            m_readingTimes->useCurrentConnection();
        const ActivePrograms::Time from = m_readingTimes ? m_readingTimes->from() : ActivePrograms::Time();
        ++m_changes;
        if (m_x11Mark && m_x11Mark->hasNewCopy())
            m_x11Change = m_changes;
        if (isEmpty()) {
            reportChange({.emptied = true}); // a program has closed; that is no copy, and a refill may follow
            return;
        }
        if (m_x11Programs) {
            if (m_undelivered == 0)
                m_x11ChangedAt = m_ownerWatch->changedAt();
            m_x11Windows = m_x11Programs->look(m_ownerWatch->owner(), m_x11ChangedAt);
        }
        // Later, because a reading must not begin inside the handling of the display's events.
        if (m_undelivered++ == 0) {
            m_from = from;
            QMetaObject::invokeMethod(this, &KguiSource::deliver, Qt::QueuedConnection);
        }
    });
}

KguiSource::~KguiSource() = default;

bool KguiSource::fitsQt()
{
    return !QGuiApplication::platformName().startsWith(u"wayland") || waylandConnection();
}

bool KguiSource::isSupported()
{
    if (QGuiApplication::platformName() == u"xcb")
        return true;
    if (!QGuiApplication::platformName().startsWith(u"wayland"))
        return false;
    // Without a protocol for it KGuiAddons falls back to Qt's clipboard, which needs the focus. Older versions tell it
    // only by the name of the class.
    const KSystemClipboard& clipboard = *KSystemClipboard::instance();
    return !QByteArrayView(typeid(clipboard).name()).contains("QtClipboard");
}

bool KguiSource::isEmpty() const
{
    if (m_ownerWatch)
        return !m_ownerWatch->hasOwner();
    const QMimeData* data = m_clipboard->mimeData(QClipboard::Clipboard);
    return !data || data->formats().isEmpty();
}

void KguiSource::deliver()
{
    Change change;
    change.changes = std::exchange(m_undelivered, 0);
    if (m_programs)
        change.findProgram = m_programs->ask(m_from);
    else if (m_x11Programs) // later, because it may have to read desktop entries, and the program may close meanwhile
        change.findProgram = [this, windows = m_x11Windows](FirstReport) { return m_x11Programs->find(windows); };
    reportChange(change);
}

bool KguiSource::hasChanged()
{
    QCoreApplication::processEvents(); // what has arrived during a reading
    return m_changes != m_offered;
}

void KguiSource::readingBegins()
{
    if (m_readingTimes) {
        m_readingTimes->useCurrentConnection();
        m_readingTimes->begin();
    }
}

void KguiSource::readingEnds()
{
    if (m_readingTimes) {
        m_readingTimes->useCurrentConnection();
        m_readingTimes->end();
    }
}

void KguiSource::catchUp()
{
    if (m_ownerWatch) {
        if (!m_ownerWatch->catchUp())
            reportChange({.emptied = true}); // nothing is certain
        return;
    }
    wl_display* const display = waylandConnection();
    bool isAnswered = display != nullptr;
    for (int i = 0; i < 2 && isAnswered; ++i) // the content comes after the news that there is one, as at the start
        isAnswered = wl_display_roundtrip(display) >= 0;
    // Newer versions of KGuiAddons tell a change a moment later than they have it.
    const bool isLast = m_undelivered > 0 || m_clipboard->mimeData(QClipboard::Clipboard) == m_offeredData.data();
    if (!isAnswered || !isLast)
        reportChange({.emptied = true});
}

Offer KguiSource::offer()
{
    m_offered = m_changes;
    m_isMarkedOnX11 = false;
    const QMimeData* data = m_clipboard->mimeData(QClipboard::Clipboard);
    m_offeredData = data;
    if (!data)
        return {};
    QElapsedTimer clock;
    clock.start();
    const QStringList formats = data->formats();
    if (formats.isEmpty() && m_isX11 && clock.elapsed() >= silenceOnX11)
        return {Outcome::NoAnswer, {}};
    Offer offer;
    for (const QString& name : formats)
        offer.names << name.toUtf8();
    m_x11Copies = m_x11Mark ? m_x11Mark->copies() : 0;
    m_x11Repeats = m_x11Mark ? m_x11Mark->repeats() : 0;
    if (m_x11Mark && m_x11Change == m_changes && !offer.names.contains(passwordMark)) {
        const X11Mark::State mark = m_x11Mark->state();
        if (mark == X11Mark::State::NoAnswer)
            return {Outcome::NoAnswer, {}}; // it may be a password
        m_isMarkedOnX11 = mark == X11Mark::State::Offered;
        if (m_isMarkedOnX11)
            offer.names << passwordMark;
    }
    return offer;
}

Content KguiSource::read(const QByteArray& name, qint64 maxBytes, QDeadlineTimer deadline)
{
    if (deadline.hasExpired())
        return {Outcome::NoAnswer, {}};
    if (hasChanged())
        return {Outcome::Gone, {}};
    if (m_isMarkedOnX11 && name == passwordMark)
        return m_x11Mark->read(maxBytes, deadline);
    const QMimeData* mimeData = m_clipboard->mimeData(QClipboard::Clipboard);
    // Newer versions of KGuiAddons tell a change a moment later than they have it.
    if (!mimeData || (!m_isX11 && mimeData != m_offeredData.data()))
        return {Outcome::Gone, {}};
    QElapsedTimer clock;
    clock.start();
    QByteArray data = mimeData->data(QString::fromUtf8(name));
    if (data.isEmpty()) {
        const bool isSilent = clock.elapsed() >= (m_isX11 ? silenceOnX11 : silenceOnWayland);
        return {isSilent ? Outcome::NoAnswer : hasChanged() ? Outcome::Gone : Outcome::Empty, {}};
    }
    bool mayBeNext = false;
    if (m_isX11 && hasChanged()) {
        // X11 asks whoever has the clipboard at that moment, so this may already be the next program's content. An
        // ordinary one is only recorded twice, which the history joins, but a password must not be used. Whether that
        // program is excluded is for the reader to say.
        const QMimeData* next = m_clipboard->mimeData(QClipboard::Clipboard);
        const QStringList names = next ? next->formats() : QStringList();
        if (names.isEmpty() || names.contains(QLatin1StringView(passwordMark)))
            return {Outcome::Gone, {}};
        mayBeNext = true;
    }
    if (m_x11Mark && m_x11Change == m_offered && m_x11Mark->copies() != m_x11Copies) {
        // The same through KWin, which tells of that copy a little later.
        if (wl_display* const display = waylandConnection())
            wl_display_roundtrip(display);
        if (!hasChanged())
            return {Outcome::Gone, {}};
        mayBeNext = true;
    }
    if (m_x11Mark && m_x11Change == m_offered && m_x11Mark->repeats() != m_x11Repeats) {
        // KWin has taken that clipboard: for this copy, if it is of a Wayland program, else for the next one.
        if (wl_display* const display = waylandConnection())
            wl_display_roundtrip(display);
        const bool isNextTold = hasChanged();
        const QMimeData* next = m_clipboard->mimeData(QClipboard::Clipboard);
        if (isNextTold ? !next || next->formats().contains(QLatin1StringView(passwordMark)) : next != m_offeredData.data())
            return {Outcome::Gone, {}};
        mayBeNext = mayBeNext || isNextTold;
    }
    if (m_x11Mark && !m_isMarkedOnX11 && m_x11Mark->hasNewCopy() && m_x11Mark->state() != X11Mark::State::None)
        return {Outcome::Gone, {}}; // the same through KWin, which asks whoever has the clipboard of the X11 programs
    if (data.size() > maxBytes)
        return {Outcome::TooLarge, {}};
    return {Outcome::Complete, std::move(data), mayBeNext};
}

} // namespace clip::recorder
