#pragma once

#include "wording.hpp"

#include <functional>

class QMenu;
class QWidget;

namespace clip::app {

enum class EntryAction { Copy, CopyPlain, SavePicture, CopyPaths, Open, ShowInFolder, ChooseFile, Pin, Delete, TurnPreview };

// Without reading the entry: whether leaving out its formatting changes anything.
bool seemsFormatted(const EntrySummary& entry);

// What the menu of an entry depends on beside the entry.
struct EntryMenuFacts {
    bool hasPlain = false;       // it can be copied without its formatting
    bool isPreviewShown = true;
    QString copyKey, plainKey;   // that do the same now; empty: none
};

// A menu with exactly the actions of this entry. It is deleted when it is closed.
QMenu* makeEntryMenu(const EntrySummary& entry, const EntryMenuFacts& facts, const Wording& wording, QWidget* parent,
                     const std::function<void(EntryAction)>& act);

} // namespace clip::app
