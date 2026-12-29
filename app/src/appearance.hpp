#pragma once

#include <QMap>
#include <QString>

namespace clip::app {

enum class Theme { System, Light, Dark };
enum class LanguageChoice { System, Russian, English };
enum class TextSize { Normal, Small, Large };
enum class Density { Spacious, Compact };

// How the user wants Clip to look. Without a choice it is as the system says.
struct Appearance {
    Theme theme{};
    LanguageChoice language{};
    TextSize textSize{};
    Density density{};
    int quickEntries = 32; // in the small window
    bool hasRowDetails = true;
    bool hasPreview = true;
    bool operator==(const Appearance&) const = default;
};

// Each setting by its key, with the word for its value, as in the settings file.
QMap<QString, QString> wordsOf(const Appearance& appearance);
// A word that is missing or unknown counts as the default of its setting alone.
Appearance appearanceOf(const QMap<QString, QString>& words);

} // namespace clip::app
