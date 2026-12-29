#pragma once

#include "choosing.hpp"
#include "history_service.hpp"
#include "wording.hpp"

namespace clip::app {

struct CopyOutcome {
    enum class Result {
        Copied,
        NotRead,     // for `error`; the clipboard is as it was
        NoPlainText, // it is as it was, too
        Refused      // the desktop has not taken the entry, or somebody else has copied since
    };
    Result result = Result::Copied;
    StoreError error = StoreError::Failed;
    EntrySummary entry; // if it could be read
};

// Asks the desktop to answer when it has dealt with everything before. Returns false if it cannot be asked.
bool askDesktop(std::function<void()> answered);

struct Desktop {
    std::function<bool(std::function<void()>)> ask = askDesktop;
    int limitMs = 1'000; // no answer by then counts as refused
};

// Puts an entry on the clipboard and says, unless the context has gone, whether it is really there. The plain form
// means something only for texts and links; the rest is always copied whole.
void copyEntry(HistoryService& service, qint64 id, Form form, QObject* context, std::function<void(const CopyOutcome&)> callback,
               const Desktop& desktop = {});

// Whether the entry that Clip has just offered is really on the clipboard. Not told if the context has gone.
void confirmCopy(QObject* context, const Desktop& desktop, const std::function<void(bool)>& callback);

QString copyFailure(const CopyOutcome& outcome, const Wording& wording);

} // namespace clip::app
