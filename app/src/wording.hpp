#pragma once

#include "clip/history_store.hpp"
#include "texts.hpp"

#include <QDateTime>
#include <QLocale>
#include <QString>
#include <QStringList>

#include <concepts>

namespace clip::app {

enum class Language { Russian, English };

// Russian if it is the first language of the system, else English.
Language languageFor(const QStringList& uiLanguages);

// Why the store has not done something, for the end of a sentence.
const Text& reasonOf(StoreError error);

// Texts, dates and numbers in the language of the window.
class Wording {
public:
    explicit Wording(Language language);

    QString operator()(const Text& text) const;
    // Fills in all values at once, so a value may contain %1 itself.
    template <std::convertible_to<QString>... Values>
        requires(sizeof...(Values) > 0)
    QString operator()(const Text& text, const Values&... values) const
    {
        return (*this)(text).arg(QString(values)...);
    }
    QString count(const Counted& thing, qint64 number) const;
    QString number(qint64 number) const;
    QString size(qint64 bytes) const;
    QString notOpened(StoreError error, const QString& history) const; // why the history could not be opened

    QString day(QDate day, QDate today) const;             // 27 декабря; 5 мая 2025
    QString heading(QDate day, QDate today) const;         // Сегодня, 27 декабря; 3 ноября
    QString time(const QDateTime& moment) const;           // 14:32
    QString moment(const QDateTime& moment, QDate today) const;         // Сегодня, 14:32; 12 декабря, 10:05
    QString ago(const QDateTime& moment, const QDateTime& now) const;   // 2 минуты назад; Вчера, 14:32

    QString fullMoment(const QDateTime& moment) const;                   // 26 декабря 2026, 18:20

    const QLocale& locale() const { return m_locale; }

private:
    Language m_language;
    QLocale m_locale;
};

} // namespace clip::app
