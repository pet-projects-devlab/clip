#pragma once

#include "wording.hpp"

#include <QList>
#include <QString>
#include <QStringList>

// The texts of the help: app/help/ru.txt and en.txt. How they are written stands at the head of ru.txt.
namespace clip::app {

// Holds if of each group at least one word does. Empty: always.
using HelpCondition = QList<QStringList>;

enum class HelpDesktop {
    Plasma, // on Wayland and on X11
    Gnome,  // on Wayland
    X11,    // without Plasma
    Other   // where Clip does not record
};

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
    int index = 0; // in its part of the file; the same in both languages
    int step = 0; // its number, if it is one
    QList<HelpDesktop> desktops = {}; // after shownHelp() for all desktops: only these have it
    bool operator==(const HelpBlock&) const = default;
};

struct HelpPart {
    QString id = {}, title = {}, group = {};
    HelpCondition condition = {};
    QList<HelpBlock> blocks = {};
    QList<HelpDesktop> desktops = {}; // as for a block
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

// What is true now on this computer.
struct HelpFacts {
    HelpDesktop desktop = HelpDesktop::Other;
    QString quick = {}, history = {}, plain = {}, pause = {}; // the combinations that work, as the user reads them; empty: none
    enum class Enter {
        Pastes,
        OnlyCopies, // chosen by the user
        CannotPaste // the desktop does not let Clip
    };
    Enter enter = Enter::CannotPaste;
    bool hasHotkeys = false; // Clip can set some
    bool leavesFormatting = false; // Enter does, and Shift+Enter keeps it
    QString maxCopy = {}, gnomeVersions = {}, version = {}; // in words
    bool operator==(const HelpFacts&) const = default;
};
QString gnomeVersions(const Wording& wording); // for which the extension was made: "48, 50 и 51"

// The parts that apply, with the values in their places and the steps numbered as they are shown. For all desktops: also what
// is only for others.
QList<HelpPart> shownHelp(const HelpText& help, const HelpFacts& facts, bool isForAllDesktops);

// Those that have each of the words in their title or text, by the rules of the history. Without a word: all.
QList<HelpPart> partsWith(const QList<HelpPart>& parts, const QString& words);

} // namespace clip::app
