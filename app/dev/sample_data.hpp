#pragma once

#include "clip/history_store.hpp"

#include <QDateTime>

namespace clip::app {

// Invented entries of the last 60 days, among them those of the mockups. More than there are by hand are made up by
// a generator. Their files are made in `folder`; some of them are changed or deleted afterwards. `added` are files of
// the user, of which only the paths, sizes and dates are taken. False if something could not be written.
bool fillSample(HistoryStore& store, const QDateTime& now, int count, const QString& folder, const QStringList& added = {});
int samplesByHand();

// Desktop entries and drawn icons of the programs of the sample, for `recorder::DesktopEntries`. "Chat" has none, as if
// it had been removed.
bool installPrograms(const QString& folder);

} // namespace clip::app
