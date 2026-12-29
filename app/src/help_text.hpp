#pragma once

#include "wording.hpp"

#include <QList>
#include <QString>
#include <QStringList>

// The texts of the help: app/help/ru.txt and en.txt. How they are written stands at the head of ru.txt.
namespace clip::app {

// Holds if of each group at least one word does. Empty: always.
using HelpCondition = QList<QStringList>;

struct HelpRun {
    enum class Kind {
        Plain,
        Name, // of a button or page
        Key,
        Link, // to the part `target`
        Value // `target` names it; shownHelp() puts the value in
    };
    Kind kind = Kind::Plain;
    QString text = {};
    QString target = {};
    bool operator==(const HelpRun&) const = default;
};

struct HelpBlock {
    enum class Kind { Heading, Paragraph, Item, Step, Warning };
    Kind kind = Kind::Paragraph;
    QList<HelpRun> runs = {};
    HelpCondition condition = {}; // that of a heading is for everything below it
    int line = 0; // in the file
    int step = 0; // its number, if it is one
    bool operator==(const HelpBlock&) const = default;
};

struct HelpPart {
    QString id, title, group;
    HelpCondition condition = {};
    QList<HelpBlock> blocks = {};
    bool operator==(const HelpPart&) const = default;
};

struct HelpText {
    QList<HelpPart> parts;
    QStringList faults; // "ru.txt:41: unknown condition ..."
};

// The first with this id, or -1.
qsizetype indexOf(const QList<HelpPart>& parts, const QString& id);

// `name` is for the faults. A faulty line becomes plain text.
HelpText readHelp(const QString& text, const QString& name);
// The texts that Clip was built with.
const HelpText& builtInHelp(Language language);

} // namespace clip::app
