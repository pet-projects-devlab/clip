#include "entry_delegate.hpp"
#include "entry_list.hpp"
#include "service_fixture.hpp"

#include <QElapsedTimer>
#include <QScrollBar>
#include <QTimeZone>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

Clock clockAt(const QDateTime& start)
{
    QElapsedTimer running;
    running.start();
    return [=] { return start.addMSecs(running.elapsed()); };
}

EntrySummary entryAt(qint64 id, const QDateTime& moment, const QString& title = {}, bool pinned = false)
{
    EntrySummary entry;
    entry.id = entry.position = id;
    entry.title = title.isEmpty() ? QString::number(id) : title;
    entry.pinned = pinned;
    entry.lastCopiedMs = entry.firstCopiedMs = moment.toMSecsSinceEpoch();
    entry.program = Program{"mail", "Почта"};
    return entry;
}

// Every row as "heading / title".
QStringList rows(const EntryList& list)
{
    QStringList result;
    for (int row = 0; row < list.rowCount(); ++row) {
        const QModelIndex index = list.index(row);
        const QString heading = index.data(EntryList::HeadingRole).toString();
        result << (heading.isEmpty() ? QString() : heading + " / ") + index.data(Qt::DisplayRole).toString();
    }
    return result;
}

// The time zone of the process, for one test.
class TimeZone {
public:
    explicit TimeZone(const char* name) : m_before(qgetenv("TZ")) { set(name); }
    ~TimeZone() { m_before.isEmpty() ? (qunsetenv("TZ"), ::tzset()) : set(m_before); }

private:
    static void set(const QByteArray& name) { qputenv("TZ", name); ::tzset(); }
    QByteArray m_before;
};

} // namespace

TEST_CASE("Days and pinned group")
{
    const QDateTime now(QDate(2026, 12, 27), QTime(15, 0));
    EntryList list(Wording(Language::Russian), clockAt(now));
    const auto on = [](int year, int month, int day) { return QDateTime(QDate(year, month, day), QTime(14, 32)); };
    list.reset({{entryAt(3, on(2026, 12, 12), "pinned", true)},
                {entryAt(9, on(2026, 12, 27), "a"), entryAt(8, on(2026, 12, 27), "b"), entryAt(7, on(2026, 12, 26), "c"),
                 entryAt(5, on(2026, 11, 3), "d"), entryAt(1, on(2025, 5, 5), "e")}, {}});
    CHECK(rows(list) == QStringList{"Закреплённые / pinned", "Сегодня, 27 декабря / a", "b", "Вчера, 26 декабря / c",
                                    "3 ноября / d", "5 мая 2025 / e"});
    CHECK(list.firstToSelect() == 1);

    SECTION("an earlier day that comes up again gets its heading again")
    {
        list.reset({{}, {entryAt(9, on(2026, 12, 26), "a"), entryAt(8, on(2026, 12, 27), "b"), entryAt(7, on(2026, 12, 26), "c")}, {}});
        CHECK(rows(list) == QStringList{"Вчера, 26 декабря / a", "Сегодня, 27 декабря / b", "Вчера, 26 декабря / c"});
    }
    SECTION("only pinned entries")
    {
        list.reset({{entryAt(3, now, "x", true), entryAt(2, now, "y", true)}, {}, {}});
        CHECK(rows(list) == QStringList{"Закреплённые / x", "y"});
        CHECK(list.firstToSelect() == 0);
    }
    SECTION("days of 23 and 25 hours in another time zone")
    {
        const TimeZone berlin("Europe/Berlin");
        const auto utc = [](int month, int day, int hour, int minute) {
            return QDateTime(QDate(2026, month, day), QTime(hour, minute), QTimeZone::UTC);
        };
        // 29 March has 23 hours there, 25 October has 25.
        list.reset({{}, {entryAt(9, utc(10, 25, 22, 59), "25 Oct, last minute"), entryAt(8, utc(10, 24, 22, 0), "25 Oct, first minute"),
                         entryAt(7, utc(10, 24, 21, 59), "24 Oct"), entryAt(6, utc(3, 29, 21, 59), "29 Mar, last minute"),
                         entryAt(5, utc(3, 28, 23, 0), "29 Mar, first minute"), entryAt(4, utc(3, 28, 22, 59), "28 Mar")}, {}});
        CHECK(rows(list) == QStringList{"25 октября / 25 Oct, last minute", "25 Oct, first minute", "24 октября / 24 Oct",
                                        "29 марта / 29 Mar, last minute", "29 Mar, first minute", "28 марта / 28 Mar"});
        CHECK(list.index(0).data(EntryList::DetailsRole).toString().startsWith("23:59"));
    }
}

namespace {

// So many entries with these numbers, the newest first; the numbers go on where those before end.
QList<EntrySummary> entries(int count, qint64 newest, const QDateTime& moment, bool pinned = false)
{
    QList<EntrySummary> result;
    for (int i = 0; i < count; ++i)
        result << entryAt(newest - i, moment, (pinned ? "p" : "o") + QString::number(i + 1), pinned);
    return result;
}

} // namespace

TEST_CASE("Newest then pinned then older")
{
    const QDateTime now(QDate(2026, 12, 27), QTime(15, 0));
    EntryList list(Wording(Language::Russian), clockAt(now), EntryList::Order::Quick, 32);
    const auto show = [&](int others, int pinned) {
        list.reset({entries(pinned, 2'000, now.addDays(-9), true), entries(others, 5'000, now.addSecs(-125)), {}});
        return rows(list);
    };
    CHECK(show(8, 2) == QStringList{"o1", "o2", "o3", "o4", "o5", "p1", "p2", "o6", "o7", "o8"});
    CHECK(list.firstToSelect() == 0);
    CHECK(list.loaded() == 10);
    CHECK(list.rowOf(2'000) == 5);
    CHECK(list.rowOf(4'995) == 7);
    CHECK(show(3, 2) == QStringList{"o1", "o2", "o3", "p1", "p2"});
    CHECK(show(0, 2) == QStringList{"p1", "p2"});
    CHECK(list.firstToSelect() == 0);
    CHECK(show(0, 0).isEmpty());
    CHECK(list.firstToSelect() == -1);

    for (const int pinned : {27, 28, 1'000}) {
        const QStringList shown = show(40, pinned);
        INFO(pinned << " pinned");
        CHECK(shown.size() == 32);
        CHECK(shown.first(5) == QStringList{"o1", "o2", "o3", "o4", "o5"});
        CHECK(shown[5] == u"p1");
        CHECK(shown.last() == u"p27");
        CHECK(list.loaded() == 40 + pinned);
        CHECK(list.rowOf(2'000 - 27) == -1); // loaded, but not listed
    }
    CHECK(show(40, 26).last() == u"o6");

    SECTION("details and the text read aloud")
    {
        EntrySummary picture = entryAt(9, now.addSecs(-125));
        picture.type = EntryType::Image;
        picture.imageSize = QSize(40, 30);
        picture.imageFormat = "image/png";
        picture.size = 5'000;
        EntrySummary file = entryAt(8, now.addSecs(-125), "Договор.docx");
        file.type = EntryType::Files;
        file.fileCount = 1;
        file.filesSize = 5'000;
        EntrySummary files = entryAt(7, now.addSecs(-125), "a.pdf, b.pdf");
        files.type = EntryType::Files;
        files.fileCount = 2;
        files.filesSize = 5'000;
        EntrySummary formatted = entryAt(6, now.addSecs(-125), "x", true);
        formatted.formatted = true;
        list.reset({{formatted}, {picture, file, files}, {}});
        const auto details = [&](int row) { return list.index(row).data(EntryList::DetailsRole).toString(); };
        CHECK(details(0) == u"2 минуты назад · Почта");
        CHECK(details(1) == u"2 минуты назад · Почта · документ Word");
        CHECK(details(2) == u"2 минуты назад · Почта");
        CHECK(details(3) == u"Закреплено · Почта · текст с оформлением");
        CHECK(list.details(3).time == u"Закреплено");
        CHECK(list.index(0).data(Qt::AccessibleTextRole) == "Картинка 40 × 30, 2 минуты назад · Почта");
    }
    SECTION("a new copy, and one of an entry that is there")
    {
        show(8, 2);
        EntrySummary again = entryAt(5'001, now, "o7");
        again.id = 5'000 - 6;
        const EntrySummary added = entryAt(5'002, now, "new");
        const EntrySummary pinned = entryAt(5'003, now, "p0", true);
        REQUIRE(list.takeNews({{pinned}, {added, again}, {}}));
        CHECK(rows(list) == QStringList{"new", "o7", "o1", "o2", "o3", "p0", "p1", "p2", "o4", "o5", "o6", "o8"});
        CHECK(list.details(0).time == u"только что");
    }
}

TEST_CASE("Headings after midnight")
{
    const QDateTime now(QDate(2026, 12, 27), QTime(23, 59, 59, 700));
    EntryList list(Wording(Language::Russian), clockAt(now));
    list.reset({{}, {entryAt(2, now, "a"), entryAt(1, now.addDays(-1), "b")}, {}});
    CHECK(rows(list) == QStringList{"Сегодня, 27 декабря / a", "Вчера, 26 декабря / b"});
    QSignalSpy changed(&list, &EntryList::dayChanged);
    REQUIRE(changed.wait(2'000));
    CHECK(rows(list) == QStringList{"Вчера, 27 декабря / a", "26 декабря / b"});
}

TEST_CASE("Row details by type")
{
    const QDateTime now(QDate(2026, 12, 27), QTime(14, 40));
    EntryList list(Wording(Language::Russian), clockAt(now));
    EntrySummary formatted = entryAt(9, now, "Порядок оплаты");
    formatted.formatted = true;
    EntrySummary link = entryAt(8, now, "https://example.com/");
    link.type = EntryType::Link;
    EntrySummary picture = entryAt(7, now, " ");
    picture.type = EntryType::Image;
    picture.title.clear();
    picture.imageSize = QSize(1600, 1200);
    picture.imageFormat = "image/png";
    picture.size = 412'000;
    EntrySummary file = entryAt(6, now, "Договор.docx");
    file.type = EntryType::Files;
    file.fileCount = 1;
    file.filesSize = 48'000;
    EntrySummary oneFolder = file;
    oneFolder.id = oneFolder.position = 1;
    oneFolder.title = "Проекты";
    oneFolder.filesSize.reset();
    EntrySummary files = entryAt(5, now, "Смета.docx, План.pdf, Акт.pdf");
    files.type = EntryType::Files;
    files.fileCount = 3;
    files.program.reset();
    EntrySummary onlyRtf = formatted;
    onlyRtf.id = onlyRtf.position = 4;
    onlyRtf.title.clear();
    EntrySummary pinned = entryAt(3, QDateTime(QDate(2026, 12, 12), QTime(10, 5)), "x", true);
    pinned.program = Program{"org.example.App", ""};
    EntrySummary unknownPicture = picture;
    unknownPicture.id = unknownPicture.position = 2;
    unknownPicture.imageSize.reset();
    list.reset({{pinned}, {formatted, link, picture, file, files, onlyRtf, unknownPicture, oneFolder}, {}});

    const auto details = [&](int row) { return list.index(row).data(EntryList::DetailsRole).toString(); };
    const auto title = [&](int row) { return list.index(row).data(Qt::DisplayRole).toString(); };
    CHECK(details(0) == u"12 декабря, 10:05 · org.example.App");
    CHECK(details(1) == u"14:40 · Почта · текст с оформлением");
    CHECK(details(2) == u"14:40 · Почта");
    CHECK(title(3) == u"Картинка 1600 × 1200");
    CHECK(details(3) == u"14:40 · Почта · PNG, 412 КБ");
    CHECK(title(4) == u"Договор.docx");
    CHECK(details(4) == u"14:40 · Почта · документ Word, 48 КБ");
    CHECK(title(5) == u"3 файла: Смета.docx, План.pdf, Акт.pdf");
    CHECK(details(5) == u"14:40 · Источник неизвестен");
    CHECK(title(6) == u"Текст с оформлением");
    CHECK(title(7) == u"Картинка");
    CHECK(list.index(1).data(Qt::AccessibleTextRole).toString()
          == u"Сегодня, 27 декабря, Порядок оплаты, 14:40 · Почта · текст с оформлением");
    CHECK(details(8) == u"14:40 · Почта · файл"); // until more than its name is known
    files.filesSize = 2'100'000;
    list.reset({{}, {files}, {}});
    CHECK(details(0) == u"14:40 · Источник неизвестен · всего 2,1 МБ");
    CHECK(rowIcon(link) == Icon::Link);
    CHECK(rowIcon(picture) == Icon::Image);
    CHECK(rowIcon(files) == Icon::File);
    CHECK(rowIcon(formatted) == Icon::Text);
}

TEST_CASE("Long history loads while scrolling")
{
    const HistoryFile file;
    prepare(file, [](HistoryStore& store) {
        for (int i = 1; i <= 350; ++i) {
            const qint64 id = valueOf(store.add(textCopy(QString::number(i))));
            if (i % 3 == 0 && i <= 360)
                REQUIRE(store.setPinned(id, true)); // 116
        }
        for (int i : {1, 2, 4, 5})
            REQUIRE(store.setPinned(i, true));
    });
    HistoryService service(file.path());
    service.open(&service, [](const Result<Opening>& opening) { REQUIRE(opening); });
    EntryList list(Wording(Language::English), clockAt(QDateTime::currentDateTime()));
    bool arrived = false;
    service.list({}, {}, &list, [&](const Result<ListPage>& page) { list.reset(valueOf(page)); arrived = true; });
    REQUIRE(eventually([&] { return arrived; }));
    CHECK(list.rowCount() == 220);

    EntryView view;
    view.setModel(&list);
    EntryDelegate delegate(Look(false, view.font()));
    view.setItemDelegate(&delegate);
    view.resize(540, 500);
    int asked = 0;
    QObject::connect(&view, &EntryView::moreNeeded, &view, [&] {
        if (!list.next() || !arrived)
            return;
        ++asked;
        arrived = false;
        service.list({}, *list.next(), &list, [&](const Result<ListPage>& page) { list.append(valueOf(page)); arrived = true; });
    });
    view.show();
    REQUIRE(QTest::qWaitForWindowExposed(&view));
    QTest::qWait(50);
    CHECK(asked == 0); // the end is far away
    REQUIRE(eventually([&] {
        view.verticalScrollBar()->setValue(view.verticalScrollBar()->maximum());
        return arrived && !list.next();
    }));
    REQUIRE(list.rowCount() == 350);
    QList<int> numbers;
    for (int row = 0; row < 350; ++row)
        numbers << list.at(row).title.toInt();
    CHECK(QSet<int>(numbers.begin(), numbers.end()).size() == 350);
    CHECK(std::ranges::is_sorted(numbers.first(120), std::greater()));
    CHECK(std::ranges::is_sorted(numbers.sliced(120), std::greater()));
    for (int row = 0; row < 350; ++row)
        CHECK(list.at(row).pinned == (row < 120));
}

TEST_CASE("Entries move within the loaded part")
{
    const QDateTime now(QDate(2026, 12, 27), QTime(15, 0));
    EntryList list(Wording(Language::Russian), clockAt(now));
    Cursor more;
    more.started = more.pinnedDone = true;
    more.othersBefore = 5;
    list.reset({{entryAt(20, now, {}, true), entryAt(10, now, {}, true)}, {entryAt(9, now), entryAt(7, now), entryAt(5, now)}, more});
    const auto ids = [&] {
        QList<qint64> result;
        for (int row = 0; row < list.rowCount(); ++row)
            result << list.at(row).id;
        return result;
    };
    CHECK(list.setPinned(7, true, false));
    CHECK(ids() == QList<qint64>{20, 10, 7, 9, 5});
    CHECK(list.at(2).pinned);
    CHECK(list.setPinned(10, false, false));
    CHECK(ids() == QList<qint64>{20, 7, 10, 9, 5});
    CHECK(list.setPinned(7, false, false));
    CHECK(ids() == QList<qint64>{20, 10, 9, 7, 5});

    const EntrySummary taken = list.take(9).value();
    CHECK(ids() == QList<qint64>{20, 10, 7, 5});
    CHECK(list.rowAt(taken) == 2); // the one that has taken its place
    CHECK(list.putBack(taken));
    CHECK(ids() == QList<qint64>{20, 10, 9, 7, 5});
    CHECK(list.rowAt(taken) == 2);
    CHECK_FALSE(list.take(1234));

    // Older than everything loaded: it comes with its page.
    CHECK_FALSE(list.putBack(entryAt(3, now)));
    CHECK(ids() == QList<qint64>{20, 10, 9, 7, 5});
    // Under the filter "pinned" an entry that is unpinned leaves the list.
    CHECK_FALSE(list.setPinned(20, false, true));
    CHECK(ids() == QList<qint64>{10, 9, 7, 5});
}

TEST_CASE("Unusual titles are drawn")
{
    const QDateTime now(QDate(2026, 12, 27), QTime(15, 0));
    EntryList list(Wording(Language::Russian), clockAt(now));
    QString zero = "a b";
    zero[1] = QChar(u'\0');
    list.reset({{}, {entryAt(9, now, QString::fromUtf8("שלום עולם договор")), entryAt(8, now, QString::fromUtf8("😀😀 договор 👨‍👩‍👧")), entryAt(7, now, zero),
                     entryAt(6, now, QString(200, u'Ш'))}, {}});
    list.setWords("договор");
    EntryView view;
    view.setModel(&list);
    EntryDelegate delegate(Look(false, view.font()));
    view.setItemDelegate(&delegate);
    view.resize(400, 300);
    view.setFrameShape(QFrame::NoFrame);
    const QImage image = view.grab().toImage();
    // Matches are marked in the first two rows, and the long title does not reach the right edge.
    const auto count = [&](const QRect& area, const QColor& colour) {
        int found = 0;
        for (int y = area.top(); y <= area.bottom(); ++y)
            for (int x = area.left(); x <= area.right(); ++x)
                found += image.pixelColor(x, y) == colour ? 1 : 0;
        return found;
    };
    for (int row = 0; row < 2; ++row)
        CHECK(count(view.visualRect(list.index(row)), coloursOf(false).mark) > 100);
    CHECK(count(view.visualRect(list.index(2)), coloursOf(false).mark) == 0);
    const QRect last = view.visualRect(list.index(3));
    CHECK(count(QRect(last.right() - 8, last.top(), 9, last.height()), coloursOf(false).ink) == 0);
}
