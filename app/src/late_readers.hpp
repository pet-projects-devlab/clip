#pragma once

#include <QtTypes>

#include <optional>

namespace clip::app {

// Whether something reads the clipboard some time after each change, as clipboard managers do. On GNOME such a request
// looks like that of a program that is being pasted into. Has no clock: all times are in ms and come from the caller.
class LateReaders {
public:
    enum class State {
        Unknown, // nothing has been observed in this login yet
        Nobody,
        Somebody // once seen it stays
    };

    static constexpr qint64 observationMs = 1'000; // from the offering of an entry
    static constexpr qint64 atOnceMs = 50;         // GNOME itself reads every new entry so early

    // Clip has put an entry on the clipboard. Ends the observation before.
    void offered(qint64 now, bool isFiles = false);
    // Somebody has asked for its data. `isTargets`: the program that is being pasted into, without doubt.
    // `isForFiles`: it has asked for the files, not for a text that comes with them.
    void request(qint64 now, bool isTargets, bool isForFiles = false);
    // Another program has copied something.
    void lost(qint64 now);
    // The entry is pasted into a program whose requests cannot be told from those of others: this observation says nothing.
    void ambiguous();

    // For a paste of files, or of anything else. Who reads other things late is taken to read files late, too.
    State state(qint64 now, bool isFiles = false) const;

private:
    void conclude(qint64 now);

    State m_state = State::Unknown;
    State m_stateOfFiles = State::Unknown;
    bool m_isFiles = false; // the entry that is observed
    std::optional<qint64> m_offeredAt; // while observing
};

} // namespace clip::app
