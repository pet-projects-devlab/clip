#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>

namespace clip {

// Characters of one text that can be found; the rest is kept but not searchable.
inline constexpr qsizetype searchableCharacters = 1'000'000;

// The beginning of a text. A character outside the basic plane counts as one and is never cut in half.
QString firstCharacters(const QString& text, qsizetype count);

// Texts that differ only in letter case, in `ё` and `е`, or in how marks are written give the same result.
QString folded(const QString& text);

// The different words of a query, folded.
QStringList searchWords(const QString& query);

// At most 200 characters, each run of white space as one space.
QString titleOf(const QString& text);

// Whether the text is one web address and nothing else.
bool isWebAddress(const QString& text);

// A file address for people: decoded, and a plain path for `file:`.
QString readableAddress(const QByteArray& uri);
QString fileName(const QString& readableAddress);

} // namespace clip
