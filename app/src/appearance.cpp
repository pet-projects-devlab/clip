#include "appearance.hpp"

#include <span>
#include <utility>

namespace clip::app {

namespace {

template <class T>
using Word = std::pair<T, const char16_t*>;

constexpr Word<Theme> themes[] = {{Theme::System, u"system"}, {Theme::Light, u"light"}, {Theme::Dark, u"dark"}};
constexpr Word<LanguageChoice> languages[] = {{LanguageChoice::System, u"system"}, {LanguageChoice::Russian, u"ru"}, {LanguageChoice::English, u"en"}};
constexpr Word<TextSize> textSizes[] = {{TextSize::Small, u"small"}, {TextSize::Normal, u"normal"}, {TextSize::Large, u"large"}};
constexpr Word<Density> densities[] = {{Density::Spacious, u"spacious"}, {Density::Compact, u"compact"}};
constexpr Word<int> entries[] = {{12, u"12"}, {32, u"32"}, {64, u"64"}, {100, u"100"}};
constexpr Word<bool> switches[] = {{true, u"true"}, {false, u"false"}};

// Calls `with` for each setting: its key, its value and the words for it.
template <class A, class With>
void forEach(A& appearance, With with)
{
    with(QStringLiteral("theme"), appearance.theme, std::span(themes));
    with(QStringLiteral("language"), appearance.language, std::span(languages));
    with(QStringLiteral("textSize"), appearance.textSize, std::span(textSizes));
    with(QStringLiteral("density"), appearance.density, std::span(densities));
    with(QStringLiteral("quickEntries"), appearance.quickEntries, std::span(entries));
    with(QStringLiteral("rowDetails"), appearance.hasRowDetails, std::span(switches));
    with(QStringLiteral("preview"), appearance.hasPreview, std::span(switches));
}

} // namespace

QMap<QString, QString> wordsOf(const Appearance& appearance)
{
    QMap<QString, QString> result;
    forEach(appearance, [&](const QString& key, const auto& value, const auto& words) {
        for (const auto& [meaning, word] : words) {
            if (meaning == value)
                result[key] = QString::fromUtf16(word);
        }
    });
    return result;
}

Appearance appearanceOf(const QMap<QString, QString>& words)
{
    Appearance result;
    forEach(result, [&](const QString& key, auto& value, const auto& known) {
        const QString given = words.value(key);
        for (const auto& [meaning, word] : known) {
            if (given == QStringView(word))
                value = meaning;
        }
    });
    return result;
}

} // namespace clip::app
