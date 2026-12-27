#include "kgui_source.hpp"
#include "format_names.hpp"

#include <KSystemClipboard>

#include <QAbstractNativeEventFilter>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QMimeData>

#include <wayland-client-core.h>
#include <xcb/xcb.h>

#include <cstdlib>
#include <typeinfo>

namespace clip::recorder {

namespace {

// KGuiAddons and Qt give up after 1 s and 5 s without data and then return nothing, as for empty data.
constexpr qint64 silenceOnWayland = 900;
constexpr qint64 silenceOnX11 = 4'500;

} // namespace

// Whether the change that Qt handles now left an owner. Qt does not tell, and the owner may be another one by now.
class KguiSource::OwnerWatch : public QAbstractNativeEventFilter {
public:
    OwnerWatch()
    {
        xcb_connection_t* display = qApp->nativeInterface<QNativeInterface::QX11Application>()->connection();
        const std::unique_ptr<xcb_query_extension_reply_t, decltype(&std::free)> xfixes(
            xcb_query_extension_reply(display, xcb_query_extension(display, 6, "XFIXES"), nullptr), &std::free);
        m_selectionEvent = xfixes && xfixes->present ? xfixes->first_event : 0;
        qApp->installNativeEventFilter(this);
    }
    bool hasOwner() const { return m_hasOwner; }

    bool nativeEventFilter(const QByteArray&, void* message, qintptr*) override
    {
        struct SelectionEvent { // of the XFixes protocol
            uint8_t type, subtype;
            uint16_t sequence;
            uint32_t window, owner, selection, time, selectionTime;
        };
        const auto* event = static_cast<const SelectionEvent*>(message);
        if (m_selectionEvent != 0 && (event->type & 0x7f) == m_selectionEvent)
            m_hasOwner = event->owner != XCB_NONE;
        return false;
    }

private:
    uint8_t m_selectionEvent = 0;
    bool m_hasOwner = true;
};

KguiSource::KguiSource(QObject* parent)
    : QObject(parent), m_clipboard(KSystemClipboard::instance()), m_isX11(QGuiApplication::platformName() == u"xcb")
{
    if (m_isX11) {
        m_ownerWatch = std::make_unique<OwnerWatch>();
    } else if (const auto* wayland = qApp->nativeInterface<QNativeInterface::QWaylandApplication>()) {
        // Wayland tells the present content like a change. It must not be taken for one: it may have been kept out
        // before. The first round trip asks for the clipboard, the second one brings its content.
        for (int i = 0; i < 2; ++i)
            wl_display_roundtrip(wayland->display());
        m_x11Mark = std::make_unique<X11Mark>();
        m_x11Change = m_changes; // who copied the present content cannot be known
    }
    connect(m_clipboard, &KSystemClipboard::changed, this, [this](QClipboard::Mode mode) {
        if (mode != QClipboard::Clipboard)
            return;
        ++m_changes;
        if (m_x11Mark && m_x11Mark->hasNewCopy())
            m_x11Change = m_changes;
        if (isEmpty())
            return; // a program has closed; that is no copy, and a refill may follow
        // Later, because a reading must not begin inside the handling of the display's events.
        if (m_undelivered++ == 0)
            QMetaObject::invokeMethod(this, &KguiSource::deliver, Qt::QueuedConnection);
    });
}

KguiSource::~KguiSource() = default;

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
    reportChange(change);
}

bool KguiSource::hasChanged()
{
    QCoreApplication::processEvents(); // what has arrived during a reading
    return m_changes != m_offered;
}

Offer KguiSource::offer()
{
    m_offered = m_changes;
    m_isMarkedOnX11 = false;
    const QMimeData* data = m_clipboard->mimeData(QClipboard::Clipboard);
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
    if (!mimeData)
        return {Outcome::Gone, {}};
    QElapsedTimer clock;
    clock.start();
    QByteArray data = mimeData->data(QString::fromUtf8(name));
    if (data.isEmpty()) {
        const bool isSilent = clock.elapsed() >= (m_isX11 ? silenceOnX11 : silenceOnWayland);
        return {isSilent ? Outcome::NoAnswer : hasChanged() ? Outcome::Gone : Outcome::Empty, {}};
    }
    if (m_isX11 && hasChanged()) {
        // X11 asks whoever has the clipboard at that moment, so this may already be the next program's content. An
        // ordinary one is only recorded twice, which the history joins, but a password must not be used.
        const QMimeData* next = m_clipboard->mimeData(QClipboard::Clipboard);
        const QStringList names = next ? next->formats() : QStringList();
        if (names.isEmpty() || names.contains(QLatin1StringView(passwordMark)))
            return {Outcome::Gone, {}};
    }
    if (m_x11Mark && !m_isMarkedOnX11 && m_x11Mark->hasNewCopy() && m_x11Mark->state() != X11Mark::State::None)
        return {Outcome::Gone, {}}; // the same through KWin, which asks whoever has the clipboard of the X11 programs
    if (data.size() > maxBytes)
        return {Outcome::TooLarge, {}};
    return {Outcome::Complete, std::move(data)};
}

} // namespace clip::recorder
