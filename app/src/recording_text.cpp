#include "recording_text.hpp"

namespace clip::app {

namespace {

using Trouble = GnomeExtension::Trouble;

} // namespace

QString recordingTrouble(const Recording& recording, const Wording& wording)
{
    if (recording.isRecorderGivenUp())
        return wording(text::reasonRecorder);
    if (recording.trouble())
        return wording(reasonOf(*recording.trouble()));
    const GnomeExtension::Reason reason = recording.extensionTrouble().value_or(GnomeExtension::Reason{});
    switch (reason.trouble) {
    case Trouble::Missing: return wording(text::reasonNoExtension);
    case Trouble::New:
    case Trouble::Updated: return wording(text::reasonNewLogin);
    case Trouble::Off: return wording(text::reasonExtensionOff);
    case Trouble::AllOff: return wording(text::reasonAllExtensionsOff);
    case Trouble::Version: return wording(text::reasonGnomeVersion, reason.detail);
    case Trouble::OwnCopy: return wording(text::reasonOwnCopy);
    case Trouble::Error: break;
    }
    return wording(text::reasonExtensionError);
}

QString namelessText(const Recording& recording, const Wording& wording)
{
    if (recording.doesNotFitQt())
        return wording(text::exclusionsNeedPackage);
    return recording.areNamesMissing() ? wording(text::programsNameless) + u' ' + wording(text::logInAgain) : QString();
}

QString recordingText(const Recording& recording, const Wording& wording)
{
    switch (recording.state()) {
    case Recording::State::On: return wording(text::recordingOn);
    case Recording::State::Paused:
        if (const std::optional<QDateTime> end = recording.pausedUntil())
            return wording(text::recordingPausedUntil, wording.time(*end));
        return wording(text::recordingPaused);
    case Recording::State::NotWorking:
        return wording(text::recordingFails, recordingTrouble(recording, wording));
    case Recording::State::Starting: return wording(text::recordingStarts);
    case Recording::State::Unsupported: break;
    }
    return wording(text::notOnThisDesktop);
}

QString extensionText(const GnomeExtension::Reason& reason, const Wording& wording)
{
    switch (reason.trouble) {
    case Trouble::Missing: return wording(text::extensionMissing);
    case Trouble::New: return wording(text::extensionNew);
    case Trouble::Off: return wording(text::extensionOff);
    case Trouble::AllOff: return wording(text::allExtensionsOff);
    case Trouble::Version: return wording(text::gnomeVersion, reason.detail);
    case Trouble::Updated: return wording(text::clipUpdated);
    case Trouble::OwnCopy: return wording(text::ownCopy, reason.detail);
    case Trouble::Error: break;
    }
    return wording(text::extensionError, reason.detail).trimmed();
}

QString reportText(const Recording::Report& report, const Wording& wording)
{
    QStringList reasons;
    int all = 0;
    for (const auto& [count, words] : {std::pair(report.tooLarge, &text::tooLarge), std::pair(report.noAnswer, &text::noAnswer),
                                       std::pair(report.lost, &text::tooManyWaiting), std::pair(report.notSaved, &text::savingFailed),
                                       std::pair(report.tooEarly, &text::tooEarly)}) {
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
