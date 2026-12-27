#include "kgui_source.hpp"
#include "format_names.hpp"

#include <KSystemClipboard>

#include <QElapsedTimer>
#include <QGuiApplication>
#include <QMimeData>

namespace clip::recorder {

namespace {

// KGuiAddons and Qt give up after 1 s and 5 s without data and then return nothing, as for empty data.
constexpr qint64 silenceOnWayland = 900;
constexpr qint64 silenceOnX11 = 4'500;

} // namespace

KguiSource::KguiSource(QObject* parent)
    : QObject(parent), m_clipboard(KSystemClipboard::instance()), m_isX11(QGuiApplication::platformName() == u"xcb")
{
    connect(m_clipboard, &KSystemClipboard::changed, this, [this](QClipboard::Mode mode) {
        if (mode == QClipboard::FindBuffer)
            return;
        ++m_changes;
        // Later, because a reading must not begin inside the handling of the display's events.
        if (m_undelivered++ == 0)
            QMetaObject::invokeMethod(this, &KguiSource::deliver, Qt::QueuedConnection);
    });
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
    return offer;
}

Content KguiSource::read(const QByteArray& name, qint64 maxBytes, QDeadlineTimer deadline)
{
    if (deadline.hasExpired())
        return {Outcome::NoAnswer, {}};
    if (hasChanged())
        return {Outcome::Gone, {}};
    const QMimeData* mimeData = m_clipboard->mimeData(QClipboard::Clipboard);
    if (!mimeData)
        return {Outcome::Gone, {}};
    QElapsedTimer clock;
    clock.start();
    QByteArray data = mimeData->data(QString::fromUtf8(name));
    if (data.isEmpty())
        return {clock.elapsed() >= (m_isX11 ? silenceOnX11 : silenceOnWayland) ? Outcome::NoAnswer : Outcome::Gone, {}};
    if (m_isX11 && hasChanged()) {
        // X11 asks whoever has the clipboard at that moment, so this may already be the next program's content. An
        // ordinary one is only recorded twice, which the history joins, but a password must not be used.
        const QMimeData* next = m_clipboard->mimeData(QClipboard::Clipboard);
        const QStringList names = next ? next->formats() : QStringList();
        if (names.isEmpty() || names.contains(QLatin1StringView(passwordMark)))
            return {Outcome::Gone, {}};
    }
    if (data.size() > maxBytes)
        return {Outcome::TooLarge, {}};
    return {Outcome::Complete, std::move(data)};
}

} // namespace clip::recorder
