#pragma once

#include "clip/history_store.hpp"

#include <QDateTime>

namespace clip::app {

// Invented entries of the last 60 days, among them those of the mockups. More than there are by hand are made up by
// a generator. False if the history could not be written.
bool fillSample(HistoryStore& store, const QDateTime& now, int count);

} // namespace clip::app
