#include "offered_entry.hpp"

#include <KSystemClipboard>

#include <QClipboard>
#include <QGuiApplication>
#include <QPointer>

#include <xcb/xcb.h>

#include <cstdlib>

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
    const QVariant data = QMimeData::retrieveData(format, type);
    emit asked(data.toByteArray().size());
    return data;
}

} // namespace clip::app
