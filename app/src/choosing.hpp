#pragma once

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

} // namespace clip::app
