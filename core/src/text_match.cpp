#include "clip/text_match.hpp"

#include "text.hpp"

#include <QHash>
#include <QTextBoundaryFinder>

#include <algorithm>
#include <vector>

namespace clip {

namespace {

constexpr qsizetype maxMatches = 1'000;

// The folded text, and for each of its units the character of the original it comes from.
struct FoldedText {
    QString text;
    std::vector<qsizetype> character;       // of each folded unit
    std::vector<qsizetype> characterStarts; // in the original, with its end as the last one
};

FoldedText foldByCharacter(const QString& text)
{
    FoldedText result;
    result.text.reserve(text.size());
    QHash<char16_t, QString> known; // most characters are single units and come up again and again
    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text);
    for (qsizetype start = 0; start < text.size();) {
        const qsizetype next = finder.toNextBoundary();
        const qsizetype end = next > start ? next : text.size();
        QString character;
        if (end - start == 1) {
            QString& entry = known[text[start].unicode()];
            if (entry.isNull())
                entry = folded(text.mid(start, 1));
            character = entry;
        } else {
            character = folded(text.mid(start, end - start));
        }
        result.text += character;
        result.character.insert(result.character.end(), static_cast<std::size_t>(character.size()),
                                static_cast<qsizetype>(result.characterStarts.size()));
        result.characterStarts.push_back(start);
        start = end;
    }
    result.characterStarts.push_back(text.size());
    return result;
}

} // namespace

QList<Match> matches(const QString& text, const QString& query)
{
    const QStringList words = searchWords(query);
    if (words.isEmpty())
        return {};
    const QString whole = folded(text);
    if (std::ranges::none_of(words, [&](const QString& word) { return whole.contains(word); }))
        return {};

    const FoldedText content = foldByCharacter(text);
    // How many more marks begin than end at each character.
    std::vector<qsizetype> change(content.characterStarts.size() + 1);
    for (const QString& word : words) {
        for (qsizetype at = content.text.indexOf(word); at >= 0; at = content.text.indexOf(word, at + 1)) {
            ++change[static_cast<std::size_t>(content.character[static_cast<std::size_t>(at)])];
            --change[static_cast<std::size_t>(content.character[static_cast<std::size_t>(at + word.size() - 1)]) + 1];
        }
    }

    QList<Match> result;
    qsizetype open = 0;
    for (std::size_t i = 0; i + 1 < content.characterStarts.size(); ++i) {
        const bool wasOpen = open > 0;
        open += change[i];
        if (open <= 0)
            continue;
        if (!wasOpen) {
            if (result.size() == maxMatches)
                break;
            result << Match{content.characterStarts[i], 0};
        }
        result.last().length = content.characterStarts[i + 1] - result.last().start;
    }
    return result;
}

} // namespace clip
