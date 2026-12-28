#include "desktop_entries.hpp"

#include <QDir>
#include <QFile>
#include <QLocale>
#include <QSet>
#include <QStandardPaths>

#include <algorithm>
#include <functional>

#include <sys/stat.h>

namespace clip::recorder {

namespace {

constexpr qsizetype maxNameLength = 100;

} // namespace

QString cleanedName(QString name)
{
    for (QChar& letter : name) {
        if (letter.category() == QChar::Other_Control)
            letter = u' ';
    }
    name = std::move(name).simplified();
    if (name.size() > maxNameLength)
        name.truncate(name[maxNameLength - 1].isHighSurrogate() ? maxNameLength - 1 : maxNameLength);
    return name;
}

namespace {

constexpr qsizetype maxFiles = 5'000;
constexpr qint64 maxFileSize = 256 * 1024;
constexpr QStringView ending = u".desktop";

qint64 changedAt(const QString& folder)
{
    struct stat info {};
    if (::stat(QFile::encodeName(folder).constData(), &info) != 0)
        return -1;
    return info.st_mtim.tv_sec * 1'000'000'000LL + info.st_mtim.tv_nsec;
}

QString unescaped(const QString& value)
{
    QString result;
    result.reserve(value.size());
    for (qsizetype i = 0; i < value.size(); ++i) {
        if (value[i] != u'\\' || i + 1 == value.size()) {
            result += value[i];
            continue;
        }
        switch (value[++i].unicode()) {
        case u's': result += u' '; break;
        case u'n': result += u'\n'; break;
        case u't': result += u'\t'; break;
        case u'r': result += u'\r'; break;
        case u'\\': result += u'\\'; break;
        default: (result += u'\\') += value[i];
        }
    }
    return result;
}

QByteArray contentOf(const QString& path)
{
    QFile file(path);
    if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly)) // a pipe would never end
        return {};
    const QByteArray content = file.read(maxFileSize + 1);
    return content.size() > maxFileSize ? QByteArray() : content;
}

struct Parsed {
    DesktopEntry entry;
    bool isDeleted = false;
};

// `names`: the keys of the name, the best one first.
std::optional<Parsed> parsed(const QByteArray& content, const QByteArrayList& names)
{
    Parsed result;
    bool isInGroup = false, isApplication = false;
    qsizetype bestName = names.size();
    for (qsizetype start = 0; start < content.size();) {
        qsizetype end = content.indexOf('\n', start);
        if (end < 0)
            end = content.size();
        const QByteArrayView line = QByteArrayView(content).sliced(start, end - start).trimmed();
        start = end + 1;
        if (line.isEmpty() || line.startsWith('#'))
            continue;
        if (line.startsWith('[')) {
            if (isInGroup)
                break; // the actions of the program
            isInGroup = line == "[Desktop Entry]";
            continue;
        }
        const qsizetype sign = line.indexOf('=');
        if (!isInGroup || sign < 0)
            continue;
        const QByteArrayView key = line.first(sign).trimmed(), value = line.sliced(sign + 1).trimmed();
        const auto text = [&] { return unescaped(QString::fromUtf8(value)); };
        if (key == "Type") {
            isApplication = value == "Application";
        } else if (key == "Icon") {
            result.entry.icon = text();
        } else if (key == "StartupWMClass") {
            result.entry.windowClass = text();
        } else if (key == "Categories") {
            for (const QString& category : text().split(u';')) {
                if (const QString name = category.trimmed(); !name.isEmpty())
                    result.entry.categories << name;
            }
        } else if (key == "NoDisplay") {
            result.entry.isHidden = value == "true";
        } else if (key == "Hidden") {
            result.isDeleted = value == "true";
        } else if (key.startsWith("Name")) {
            const qsizetype place = std::ranges::find(names, key) - names.begin();
            if (place < bestName) {
                bestName = place;
                result.entry.name = cleanedName(text());
            }
        }
    }
    return isApplication || result.isDeleted ? std::optional(result) : std::nullopt;
}

QByteArrayList nameKeys(const QStringList& languages)
{
    QByteArrayList keys;
    if (!languages.isEmpty()) { // "ru-RU" or "ru-Cyrl-RU"
        const QStringList parts = QString(languages.first()).replace(u'_', u'-').split(u'-');
        if (parts.size() > 1)
            keys << "Name[" + parts.first().toUtf8() + '_' + parts.last().toUtf8() + ']';
        keys << "Name[" + parts.first().toUtf8() + ']';
    }
    return keys << "Name";
}

QString idIn(const QString& desktopFile)
{
    const QString name = desktopFile.section(u'/', -1);
    return name.endsWith(ending) ? name.chopped(ending.size()) : name;
}

} // namespace

DesktopEntries DesktopEntries::read()
{
    return read(QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation), QLocale::system().uiLanguages());
}

DesktopEntries DesktopEntries::read(const QStringList& folders, const QStringList& languages)
{
    DesktopEntries result;
    const QByteArrayList names = nameKeys(languages);
    QSet<QString> ids, visited; // also of deleted entries, which hide those of the later folders
    qsizetype files = 0;
    const std::function<void(const QString&, const QString&)> readFolder = [&](const QString& path, const QString& prefix) {
        result.m_folders << Folder{path, changedAt(path)}; // first, so that what comes meanwhile is noticed later
        const QString real = QDir(path).canonicalPath();
        if (real.isEmpty() || visited.contains(real))
            return;
        visited << real;
        const QFileInfoList inside = QDir(path).entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        for (const QFileInfo& file : inside) {
            if (file.isDir()) {
                readFolder(file.filePath(), prefix + file.fileName() + u'-');
                continue;
            }
            if (!file.fileName().endsWith(ending) || ++files > maxFiles)
                continue;
            const QString id = prefix + file.fileName().chopped(ending.size());
            if (ids.contains(id))
                continue;
            std::optional<Parsed> found = parsed(contentOf(file.filePath()), names);
            if (!found)
                continue;
            ids << id;
            if (found->isDeleted)
                continue;
            found->entry.id = id;
            result.m_entries << std::move(found->entry);
        }
    };
    for (const QString& folder : folders)
        readFolder(folder, {});

    std::ranges::sort(result.m_entries, {}, &DesktopEntry::id);
    for (const bool hidden : {false, true}) {
        for (qsizetype i = 0; i < result.m_entries.size(); ++i) {
            const DesktopEntry& entry = result.m_entries[i];
            if (entry.isHidden != hidden)
                continue;
            const auto add = [i](QHash<QString, qsizetype>& index, const QString& key) {
                if (!key.isEmpty() && !index.contains(key))
                    index.insert(key, i);
            };
            add(result.m_byId, entry.id);
            add(result.m_byLowerId, entry.id.toLower());
            add(result.m_byClass, entry.windowClass.toLower());
        }
    }
    return result;
}

const DesktopEntry* DesktopEntries::find(const QString& desktopFile, const QString& windowClass) const
{
    const QString id = idIn(desktopFile), lowerClass = windowClass.toLower();
    const QString whole = desktopFile.section(u'/', -1); // "com.bitwarden.desktop" is an id and no name of a file
    for (const auto& [index, key] : {std::pair(&m_byId, whole), std::pair(&m_byId, id), std::pair(&m_byLowerId, whole.toLower()),
                                     std::pair(&m_byLowerId, id.toLower()), std::pair(&m_byLowerId, lowerClass),
                                     std::pair(&m_byClass, lowerClass)}) {
        if (const auto found = index->constFind(key); found != index->constEnd())
            return &m_entries[*found];
    }
    return nullptr;
}

std::optional<Program> DesktopEntries::programFor(const QString& desktopFile, const QString& windowClass) const
{
    if (const DesktopEntry* entry = find(desktopFile, windowClass))
        return Program{entry->id, entry->name.isEmpty() ? cleanedName(entry->id) : entry->name};
    QString name = cleanedName(windowClass);
    if (name.isEmpty())
        name = cleanedName(idIn(desktopFile));
    return name.isEmpty() ? std::nullopt : std::optional(Program{name, name});
}

bool DesktopEntries::isOutdated() const
{
    return std::ranges::any_of(m_folders, [](const Folder& folder) { return changedAt(folder.path) != folder.changed; });
}

} // namespace clip::recorder
