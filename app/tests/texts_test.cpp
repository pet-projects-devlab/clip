#include "printing.hpp"
#include "wording.hpp"

using namespace clip::app;

TEST_CASE("Russian and English texts")
{
    CHECK(languageFor({"ru-RU", "en-US"}) == Language::Russian);
    CHECK(languageFor({"ru"}) == Language::Russian);
    CHECK(languageFor({"en-GB"}) == Language::English);
    CHECK(languageFor({"de-DE", "ru-RU"}) == Language::English);
    CHECK(languageFor({"run-BI"}) == Language::English);
    CHECK(languageFor({}) == Language::English);

    const Wording russian(Language::Russian), english(Language::English);
    CHECK(russian(text::searchHistory) == u"Поиск по истории");
    CHECK(english(text::searchHistory) == u"Search history");

    struct Case { qint64 number; QString russian, english; };
    for (const Case& c : {Case{0, "0 записей", "0 entries"}, Case{1, "1 запись", "1 entry"}, Case{3, "3 записи", "3 entries"},
                          Case{5, "5 записей", "5 entries"}, Case{11, "11 записей", "11 entries"}, Case{12, "12 записей", "12 entries"},
                          Case{21, "21 запись", "21 entries"}, Case{104, "104 записи", "104 entries"},
                          Case{12'480, "12\u00a0480 записей", "12,480 entries"}}) {
        CHECK(russian.count(text::entries, c.number) == c.russian);
        CHECK(english.count(text::entries, c.number) == c.english);
    }
    CHECK(russian.count(text::characters, 184) == u"184 символа");
    CHECK(russian.count(text::files, 21) == u"21 файл");
    CHECK(russian(text::foundOf, russian.number(7), russian.number(12'480)) == u"Найдено 7 из 12\u00a0480");
    // A value that looks like a placeholder stays as it is.
    CHECK(russian(text::foundOf, "%2", "x") == u"Найдено %2 из x");
}

TEST_CASE("Full dates in words")
{
    const QDateTime moment(QDate(2026, 12, 26), QTime(18, 20));
    CHECK(Wording(Language::Russian).fullMoment(moment) == u"26 декабря 2026, 18:20");
    CHECK(Wording(Language::English).fullMoment(moment) == u"26 December 2026, 18:20");
}

TEST_CASE("Sizes in words")
{
    const Wording russian(Language::Russian), english(Language::English);
    struct Case { qint64 bytes; QString russian, english; };
    for (const Case& c : {Case{0, "0 Б", "0 B"}, Case{999, "999 Б", "999 B"}, Case{1'000, "1 КБ", "1 KB"},
                          Case{1'340, "1,3 КБ", "1.3 KB"}, Case{48'200, "48 КБ", "48 KB"}, Case{999'700, "1 МБ", "1 MB"},
                          Case{2'100'000, "2,1 МБ", "2.1 MB"}, Case{318'400'000, "318 МБ", "318 MB"},
                          Case{1'500'000'000, "1,5 ГБ", "1.5 GB"}}) {
        CHECK(russian.size(c.bytes) == c.russian);
        CHECK(english.size(c.bytes) == c.english);
    }
}

TEST_CASE("Days in words")
{
    const Wording russian(Language::Russian), english(Language::English);
    const QDate today(2026, 12, 27);
    struct Case { QDate day; QString russian, english; };
    for (const Case& c : {Case{today, "Сегодня, 27 декабря", "Today, 27 December"},
                          Case{QDate(2026, 12, 26), "Вчера, 26 декабря", "Yesterday, 26 December"},
                          Case{QDate(2026, 11, 3), "3 ноября", "3 November"},
                          Case{QDate(2025, 5, 5), "5 мая 2025", "5 May 2025"},
                          Case{QDate(2027, 1, 1), "1 января 2027", "1 January 2027"}}) {
        CHECK(russian.heading(c.day, today) == c.russian);
        CHECK(english.heading(c.day, today) == c.english);
    }
    CHECK(russian.heading(QDate(2025, 12, 31), QDate(2026, 1, 1)) == u"Вчера, 31 декабря");
    CHECK(russian.moment(QDateTime(QDate(2026, 12, 27), QTime(9, 5)), today) == u"Сегодня, 09:05");
    CHECK(russian.moment(QDateTime(QDate(2026, 12, 12), QTime(10, 5)), today) == u"12 декабря, 10:05");
    CHECK(english.moment(QDateTime(QDate(2025, 5, 5), QTime(23, 59)), today) == u"5 May 2025, 23:59");
}
