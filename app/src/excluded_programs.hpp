#pragma once

#include "desktop_entries.hpp"

#include <QList>
#include <QString>
#include <QStringList>

namespace clip::app {

// A program from which nothing is recorded, with all ids under which it is known. They are compared without regard to case.
struct Exclusion {
    QString name;
    QStringList ids;
    QString key = {}; // of a known password manager, in the settings; else empty

    bool isKnown() const { return !key.isEmpty(); }
    bool covers(const QString& id) const { return ids.contains(id, Qt::CaseInsensitive); }
    bool operator==(const Exclusion&) const = default;
};

// The password managers that are excluded from the start.
const QList<Exclusion>& knownManagers();

bool isExcluded(const QList<Exclusion>& exclusions, const QString& id);

// A program that can be excluded.
struct Choice {
    Exclusion exclusion;
    bool isInHistory = false; // it has entries
    bool isNameShared = false; // another one on offer has the same name, so its id has to be shown
};

// Those of the history in their order, then the other installed ones by name. Packages of one program are one choice.
QList<Choice> choices(const QList<Program>& ofHistory, const QList<recorder::DesktopEntry>& installed, const QList<Exclusion>& excluded);

} // namespace clip::app
