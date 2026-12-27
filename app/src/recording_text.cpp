#include "recording_text.hpp"

namespace clip::app {

QString recordingText(const Recording& recording, const Wording& wording)
{
    switch (recording.state()) {
    case Recording::State::On: return wording(text::recordingOn);
    case Recording::State::Paused: return wording(text::recordingPaused);
    case Recording::State::NotWorking:
        return wording(text::recordingFails, wording(recording.isRecorderGivenUp() ? text::reasonRecorder : reasonOf(*recording.trouble())));
    case Recording::State::Unsupported: break;
    }
    const bool isGnome = qgetenv("XDG_CURRENT_DESKTOP").split(':').contains("GNOME");
    return wording(isGnome ? text::notOnGnome : text::notOnThisDesktop);
}

QString reportText(const Recording::Report& report, const Wording& wording)
{
    QStringList reasons;
    int all = 0;
    for (const auto& [count, words] : {std::pair(report.tooLarge, &text::tooLarge), std::pair(report.noAnswer, &text::noAnswer),
                                       std::pair(report.lost, &text::tooManyWaiting), std::pair(report.notSaved, &text::savingFailed)}) {
        all += count;
        if (count > 0)
            reasons << wording(*words, wording.number(count));
    }
    QStringList sentences;
    if (all > 0)
        sentences << wording(text::notRecorded, wording.number(all), reasons.join(QStringLiteral("; ")));
    if (report.withoutFormatting > 0)
        sentences << wording(text::recordedWithoutFormatting, wording.number(report.withoutFormatting));
    return sentences.join(u' ');
}

} // namespace clip::app
