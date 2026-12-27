#pragma once

#include <QList>
#include <QString>

namespace clip {

// A marked place, in UTF-16 units of the original text.
struct Match {
    qsizetype start = 0;
    qsizetype length = 0;
    bool operator==(const Match&) const = default;
};

// Where the words of a query stand in a text, under the same rules as the search. Whole characters with their
// marks, in the order of the text, touching ones joined, at most the first 1,000.
QList<Match> matches(const QString& text, const QString& query);

} // namespace clip
