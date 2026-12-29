#pragma once

#include "clip/history_store.hpp"

#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>

#include <optional>

namespace clip::recorder {

struct DesktopEntry {
    QString id; // without ".desktop"
    QString name;
    QString icon;
    QString windowClass;
    QStringList categories;
    bool isHidden = false; // from menus
};

// One line without control characters, of limited length.
QString cleanedName(QString name);

// The installed programs as they were when they were read.
class DesktopEntries {
public:
    // The first folder that has an id wins. Of the languages only the first one counts, else the general name.
    static DesktopEntries read(const QStringList& folders, const QStringList& languages);
    // Of this session.
    static DesktopEntries read();

    // By the id, then by the class of the window. Null if there is none.
    const DesktopEntry* find(const QString& desktopFile, const QString& windowClass) const;
    // As it is stored; without an entry the class stands for the name.
    std::optional<Program> programFor(const QString& desktopFile, const QString& windowClass) const;
    const QList<DesktopEntry>& all() const { return m_entries; } // by id
    // Whether something has been installed or removed since.
    bool isOutdated() const;

private:
    struct Folder {
        QString path;
        qint64 changed; // in nanoseconds, -1 if there is none
    };

    QList<DesktopEntry> m_entries;
    QHash<QString, qsizetype> m_byId;
    QHash<QString, qsizetype> m_byLowerId;
    QHash<QString, qsizetype> m_byClass; // in small letters
    QList<Folder> m_folders;
};

} // namespace clip::recorder
