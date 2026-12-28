#include "offered_entry.hpp"

#include <QClipboard>
#include <QGuiApplication>

namespace clip::app {

const OfferedEntry* OfferedEntry::current()
{
    const QClipboard* clipboard = QGuiApplication::clipboard();
    return clipboard->ownsClipboard() ? qobject_cast<const OfferedEntry*>(clipboard->mimeData()) : nullptr;
}

QVariant OfferedEntry::retrieveData(const QString& format, QMetaType type) const
{
    const QVariant data = QMimeData::retrieveData(format, type);
    emit asked(data.toByteArray().size());
    return data;
}

} // namespace clip::app
