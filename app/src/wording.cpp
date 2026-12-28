#include "wording.hpp"

namespace clip::app {

Language languageFor(const QStringList& uiLanguages)
{
    const QString first = uiLanguages.value(0).toLower();
    return first == u"ru" || first.startsWith(u"ru-") || first.startsWith(u"ru_") ? Language::Russian : Language::English;
}

void SharedLanguage::set(Language wanted)
{
    language = wanted;
    locale = wanted == Language::Russian ? QLocale(QLocale::Russian, QLocale::Russia) : QLocale(QLocale::English, QLocale::UnitedKingdom);
}

void Wording::setLanguage(Language language)
{
    if (language == m_shared->language)
        return;
    m_shared->set(language);
    emit m_shared->changed();
}

const Text& reasonOf(StoreError error)
{
    switch (error) {
    case StoreError::NotFound: return text::reasonGone;
    case StoreError::Busy: return text::reasonBusy;
    case StoreError::NoAccess: return text::reasonNoAccess;
    case StoreError::DiskFull: return text::reasonDiskFull;
    case StoreError::Damaged: return text::reasonDamaged;
    default: return text::reasonUnknown;
    }
}

QString Wording::notOpened(StoreError error, const QString& history) const
{
    switch (error) {
    case StoreError::NewerVersion: return (*this)(text::newerVersion);
    case StoreError::NotClipHistory: return (*this)(text::notClipHistory, history);
    case StoreError::NoAccess: return (*this)(text::noAccessTo, history);
    case StoreError::Busy: return (*this)(text::historyBusy);
    case StoreError::DiskFull: return (*this)(text::diskFull);
    case StoreError::Damaged: return (*this)(text::historyDamaged);
    default: return (*this)(text::cannotOpen);
    }
}

QString Wording::operator()(const Text& text) const
{
    return QString::fromUtf16(m_shared->language == Language::Russian ? text.russian : text.english);
}

QString Wording::count(const Counted& thing, qint64 number) const
{
    const char16_t* form = number == 1 ? thing.englishOne : thing.englishMany;
    if (m_shared->language == Language::Russian) {
        const qint64 last = number % 10, lastTwo = number % 100;
        const bool teen = lastTwo >= 11 && lastTwo <= 14;
        form = !teen && last == 1 ? thing.one : !teen && last >= 2 && last <= 4 ? thing.few : thing.many;
    }
    return QString::fromUtf16(form).arg(this->number(number));
}

QString Wording::number(qint64 number) const
{
    return m_shared->locale.toString(number);
}

QString Wording::size(qint64 bytes) const
{
    static constexpr Text units[] = {{u"%1 Б", u"%1 B"}, {u"%1 КБ", u"%1 KB"}, {u"%1 МБ", u"%1 MB"}, {u"%1 ГБ", u"%1 GB"}};
    double value = static_cast<double>(bytes);
    std::size_t unit = 0;
    for (; value >= 999.5 && unit + 1 < std::size(units); ++unit)
        value /= 1000;
    const bool withTenth = unit > 0 && value < 9.95 && qRound(value * 10) % 10 != 0;
    return (*this)(units[unit], m_shared->locale.toString(value, 'f', withTenth ? 1 : 0));
}

QString Wording::day(QDate day, QDate today) const
{
    const bool thisYear = day.year() == today.year() || day == today.addDays(-1);
    return m_shared->locale.toString(day, thisYear ? QStringLiteral("d MMMM") : QStringLiteral("d MMMM yyyy"));
}

QString Wording::heading(QDate day, QDate today) const
{
    const QString date = this->day(day, today);
    if (day == today)
        return (*this)(text::dayWithName, (*this)(text::today), date);
    if (day == today.addDays(-1))
        return (*this)(text::dayWithName, (*this)(text::yesterday), date);
    return date;
}

QString Wording::time(const QDateTime& moment) const
{
    return m_shared->locale.toString(moment.time(), QStringLiteral("HH:mm"));
}

QString Wording::fullMoment(const QDateTime& moment) const
{
    return (*this)(text::dayWithName, m_shared->locale.toString(moment.date(), QStringLiteral("d MMMM yyyy")), time(moment));
}

QString Wording::ago(const QDateTime& moment, const QDateTime& now) const
{
    const qint64 minutes = moment.secsTo(now) / 60; // below zero if the clock was set back
    if (minutes < 1)
        return (*this)(text::justNow);
    if (minutes < 60)
        return count(text::minutesAgo, minutes);
    return moment.date() == now.date() ? count(text::hoursAgo, minutes / 60) : this->moment(moment, now.date());
}

QString Wording::moment(const QDateTime& moment, QDate today) const
{
    const QDate date = moment.date();
    const QString name = date == today ? (*this)(text::today)
        : date == today.addDays(-1)    ? (*this)(text::yesterday)
                                       : day(date, today);
    return (*this)(text::dayWithName, name, time(moment));
}

} // namespace clip::app
