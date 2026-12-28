#include "offered_entry.hpp"

#include <KSystemClipboard>

#include <QClipboard>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusReply>
#include <QDBusUnixFileDescriptor>
#include <QFile>
#include <QGuiApplication>
#include <QPointer>
#include <QUrl>

#include <fcntl.h>
#include <xcb/xcb.h>

#include <cstdlib>
#include <utility>

namespace clip::app {

namespace {

QPointer<const QMimeData> offeredWithoutKeyboard; // on Wayland; gone as soon as somebody else has copied

template <class T>
std::unique_ptr<T, decltype(&std::free)> owned(T* reply)
{
    return {reply, &std::free};
}

// The X server knows that another program has copied before Qt has heard of it.
bool isOwnerOnX11()
{
    xcb_connection_t* const x = qGuiApp->nativeInterface<QNativeInterface::QX11Application>()->connection();
    static const xcb_atom_t clipboard = [x]() -> xcb_atom_t {
        const auto reply = owned(xcb_intern_atom_reply(x, xcb_intern_atom(x, 0, 9, "CLIPBOARD"), nullptr));
        return reply ? reply->atom : xcb_atom_t(XCB_ATOM_NONE);
    }();
    const auto reply = owned(xcb_get_selection_owner_reply(x, xcb_get_selection_owner(x, clipboard), nullptr));
    const xcb_setup_t* setup = xcb_get_setup(x);
    return reply && (reply->owner & ~setup->resource_id_mask) == setup->resource_id_base; // a window of this program
}

// Qt offers files in this format, too (from 6.12 on). A program with this Qt asks for nothing else. If it cannot redeem the
// answer, it takes the answer itself for the list (6.12.1) or asks for the list (later ones).
const QString formatOfPortal = QStringLiteral("application/vnd.portal.filetransfer");
const QString formatOfFiles = QStringLiteral("text/uri-list");

// What goes out. Qt keeps a list of files as addresses.
QByteArray bytesOf(const QVariant& data)
{
    if (data.typeId() != QMetaType::QVariantList)
        return data.toByteArray();
    QByteArray list;
    for (const QVariant& address : data.toList())
        list += address.toUrl().toEncoded() + "\r\n";
    return list;
}

QDBusMessage askFilePortal(const QString& method, const QVariantList& arguments)
{
    QDBusMessage call = QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.portal.Documents"), QStringLiteral("/org/freedesktop/portal/documents"),
                                                       QStringLiteral("org.freedesktop.portal.FileTransfer"), method);
    call.setArguments(arguments);
    return QDBusConnection::sessionBus().call(call, QDBus::Block, 1'000);
}

// Hands files over to the portal, as Qt would; Qt does not say when that fails. Returns the number of the transfer or nothing.
QByteArray transferOf(const QVariantList& addresses)
{
    using Files = QList<QDBusUnixFileDescriptor>;
    constexpr qsizetype mostAtOnce = 16;
    qDBusRegisterMetaType<Files>();
    QList<Files> parts;
    for (const QVariant& address : addresses) {
        const QUrl url = address.toUrl();
        const int file = url.isLocalFile() ? ::open(QFile::encodeName(url.toLocalFile()).constData(), O_PATH | O_CLOEXEC) : -1;
        if (file < 0)
            continue;
        if (parts.isEmpty() || parts.last().size() == mostAtOnce)
            parts.emplaceBack();
        parts.last().emplaceBack().giveFileDescriptor(file);
    }
    if (parts.isEmpty())
        return {};
    const QDBusReply<QString> key = askFilePortal(QStringLiteral("StartTransfer"), {QVariantMap{{QStringLiteral("writable"), true}, {QStringLiteral("autostop"), true}}});
    if (!key.isValid())
        return {};
    for (const Files& part : std::as_const(parts)) {
        if (askFilePortal(QStringLiteral("AddFiles"), {key.value(), QVariant::fromValue(part), QVariantMap()}).type() != QDBusMessage::ReplyMessage)
            return {};
    }
    return key.value().toUtf8();
}

} // namespace

const OfferedEntry* OfferedEntry::current()
{
    const QClipboard* clipboard = QGuiApplication::clipboard();
    const QMimeData* data = nullptr;
    if (clipboard->ownsClipboard()) {
        if (QGuiApplication::platformName() == u"xcb" && !isOwnerOnX11())
            return nullptr;
        data = clipboard->mimeData();
    } else if (offeredWithoutKeyboard && KSystemClipboard::instance()->mimeData(QClipboard::Clipboard) == offeredWithoutKeyboard.data()) {
        data = offeredWithoutKeyboard.data();
    }
    return qobject_cast<const OfferedEntry*>(data);
}

void OfferedEntry::offer(std::unique_ptr<QMimeData> entry)
{
    if (QGuiApplication::platformName().startsWith(u"wayland")) {
        offeredWithoutKeyboard = entry.get();
        KSystemClipboard::instance()->setMimeData(entry.release(), QClipboard::Clipboard);
    } else {
        QGuiApplication::clipboard()->setMimeData(entry.release());
    }
}

QVariant OfferedEntry::retrieveData(const QString& format, QMetaType type) const
{
    QVariant data = QMimeData::retrieveData(format, type);
    if (format == formatOfPortal && bytesOf(data).isEmpty() && hasFormat(formatOfFiles)) {
        const QVariant files = QMimeData::retrieveData(formatOfFiles, QMetaType::fromType<QVariantList>());
        const QByteArray transfer = transferOf(files.toList());
        data = transfer.isEmpty() ? bytesOf(files) : transfer;
    }
    if (const qsizetype size = bytesOf(data).size(); size > 0)
        emit asked(size, format == formatOfFiles || format == formatOfPortal || format == u"x-special/gnome-copied-files");
    return data;
}

} // namespace clip::app
