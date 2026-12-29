#pragma once

#include "entry_list.hpp"
#include "entry_delegate.hpp"
#include "wording.hpp"

#include <QAbstractButton>
#include <QLabel>
#include <QLineEdit>

#include <algorithm>

namespace clip::test {

// Everything that a user can learn of the parts without seeing them.
inline QStringList wordsIn(const QWidget& root)
{
    QStringList result;
    for (const QWidget* widget : root.findChildren<QWidget*>()) {
        if (!widget->isVisibleTo(&root))
            continue;
        const auto* label = qobject_cast<const QLabel*>(widget);
        const auto* button = qobject_cast<const QAbstractButton*>(widget);
        result << QStringList{widget->metaObject()->className(), widget->objectName(), widget->accessibleName(), widget->toolTip(),
                              label ? label->text() : button ? button->text() : QString()}.join(u'|');
    }
    return result;
}

inline bool isRussian(const QString& text)
{
    return std::ranges::any_of(text, [](QChar letter) { return letter.script() == QChar::Script_Cyrillic; });
}

// What the windows say now. The names of the languages themselves are always the same.
inline QStringList saidIn(const QWidget& window)
{
    QStringList result = wordsIn(window);
    for (const QWidget* widget : window.findChildren<QWidget*>()) {
        if (const auto* field = qobject_cast<const QLineEdit*>(widget); field && !widget->isHidden())
            result << field->placeholderText();
        if (const auto* view = qobject_cast<const app::EntryView*>(widget)) {
            for (int row = 0; row < view->model()->rowCount(); ++row) {
                for (const int role : {static_cast<int>(Qt::AccessibleTextRole), static_cast<int>(app::EntryList::HeadingRole)})
                    result << view->model()->index(row, 0).data(role).toString();
            }
        }
    }
    result << window.windowTitle();
    return result;
}

inline QStringList inWrongLanguage(const QStringList& said, app::Language language)
{
    QStringList result;
    for (const QString& words : said) {
        const bool isWrong = language == app::Language::English ? isRussian(words) : std::ranges::any_of(words.split(u'|'), [](const QString& part) {
            return QStringList{"Copy", "Delete", "Undo", "Menu", "Search history", "Today", "Settings", "Pin", "Theme", "Appearance", "General"}.contains(part);
        });
        if (isWrong)
            result << words;
    }
    return result;
}

} // namespace clip::test
