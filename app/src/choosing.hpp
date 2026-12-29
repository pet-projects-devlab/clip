#pragma once

#include "wording.hpp"

namespace clip::app {

// What is copied of an entry: all its formats, only its plain text, or that if it has one.
enum class Form { Whole, Plain, PlainIfPossible };

// What choosing an entry does.
struct Choosing {
    bool pastes = true; // else it only copies
    bool isPlain = false; // Shift turns it round
    Form form(bool withShift) const;
    bool operator==(const Choosing&) const = default;
};

// What the keys do, for the hints of both windows.
struct ChoiceWords {
    QString enter, shiftEnter;
};
// `canPaste`: there is a program to paste into, and the user wants it. `program` is its name, or empty where it is not named.
ChoiceWords choiceWords(const Choosing& choosing, bool canPaste, const QString& program, const Wording& wording);

} // namespace clip::app
