#include "clipboard.hpp"
#include "file_checker.hpp"
#include "format_names.hpp"
#include "offered_entry.hpp"

#include <QMimeData>

#include <algorithm>

namespace clip::app {

namespace {

const QString plainText = QStringLiteral("text/plain");

const Format* plainTextIn(const Entry& entry)
{
    const Format* found = nullptr;
    for (const Format& format : entry.formats) {
        const QByteArray name = format.name.trimmed().toLower();
        if (name == "text/plain")
            return &format;
        if (!found && name.split(';').constFirst().trimmed() == "text/plain")
            found = &format;
    }
    return found;
}

// So that the recorder does not take it for a new copy.
void addOwnMark(QMimeData& data)
{
    data.setData(QString::fromLatin1(recorder::ownMark), "1");
}

} // namespace

std::unique_ptr<QMimeData> clipboardDataOf(const Entry& entry)
{
    auto data = std::make_unique<OfferedEntry>(entry.summary.id);
    static const QByteArrayList namesForFiles{"text/uri-list", "x-special/gnome-copied-files", "application/x-kde-cutselection"};
    for (const Format& format : entry.formats) {
        if (!namesForFiles.contains(format.name) || (entry.files.isEmpty() && format.name == "text/uri-list"))
            data->setData(QString::fromUtf8(format.name), format.data);
    }
    if (!entry.files.isEmpty()) {
        QByteArray addresses;
        QByteArray forGnome = "copy";
        for (const FileDetails& file : entry.files) {
            addresses += file.uri + "\r\n";
            forGnome += '\n' + file.uri;
        }
        data->setData(QStringLiteral("text/uri-list"), addresses);
        data->setData(QStringLiteral("x-special/gnome-copied-files"), forGnome);
    }
    // Many programs only ask for the short name.
    if (const Format* plain = plainTextIn(entry); plain && !data->hasFormat(plainText))
        data->setData(plainText, plain->data);
    addOwnMark(*data);
    return data;
}

std::unique_ptr<QMimeData> plainClipboardDataOf(const Entry& entry)
{
    const Format* plain = plainTextIn(entry);
    if (!plain)
        return nullptr;
    auto data = std::make_unique<OfferedEntry>(entry.summary.id);
    data->setData(plainText, plain->data);
    addOwnMark(*data);
    return data;
}

std::unique_ptr<QMimeData> pathsDataOf(const Entry& entry)
{
    QByteArrayList lines;
    for (const FileDetails& file : entry.files) {
        const QByteArray path = FileChecker::localPath(file.uri).value_or(QByteArray());
        const QString text = QString::fromUtf8(path);
        const bool isLine = !path.isEmpty() && text.toUtf8() == path && std::ranges::none_of(text, [](QChar character) {
            return character.category() == QChar::Other_Control || character.category() == QChar::Separator_Line
                || character.category() == QChar::Separator_Paragraph;
        });
        lines << (isLine ? path : file.uri);
    }
    auto data = std::make_unique<QMimeData>();
    data->setData(plainText, lines.join('\n'));
    addOwnMark(*data);
    return data;
}

bool hasFormattingToLeaveOut(const Entry& entry)
{
    if (entry.summary.type != EntryType::Text && entry.summary.type != EntryType::Link)
        return false;
    return plainTextIn(entry) && std::ranges::any_of(entry.formats, [](const Format& format) {
        return format.name.split(';').constFirst().trimmed().toLower() != "text/plain";
    });
}

} // namespace clip::app
