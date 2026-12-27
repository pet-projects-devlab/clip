#include "window_fixture.hpp"

#include <QCalendarWidget>
#include <QDialog>
#include <QMenu>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

QMenu* openMenu(WindowTest& test, const char* button)
{
    test.click(button);
    REQUIRE(eventually([] { return qobject_cast<QMenu*>(QApplication::activePopupWidget()); }));
    return qobject_cast<QMenu*>(QApplication::activePopupWidget());
}

QStringList textsOf(const QMenu* menu)
{
    QStringList result;
    for (const QAction* action : menu->actions())
        result << action->text();
    return result;
}

// Chooses with the keyboard, as a user would.
void choose(WindowTest& test, const char* button, int line)
{
    QMenu* menu = openMenu(test, button);
    menu->setActiveAction(menu->actions().at(line));
    QTest::keyClick(menu, Qt::Key_Return);
    REQUIRE(eventually([] { return !QApplication::activePopupWidget(); }));
}

} // namespace

TEST_CASE("Filters apply together in the window")
{
    WindowTest test;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const Program browser{"browser", "Браузер"}, mail{"mail", "Почта"};
    prepare(test.file, [&](HistoryStore& store) {
        const auto add = [&](const QString& text, bool pinned, qint64 time, const Program& program) {
            NewEntry copy = textCopy(text, time);
            copy.program = program;
            REQUIRE(store.setPinned(valueOf(store.add(copy)), pinned));
        };
        add("https://example.com/wrong-word", true, now, browser);
        add("договор в тексте", true, now, browser);
        add("https://example.com/договор-не-закреплён", false, now, browser);
        add("https://example.com/договор-давно", true, now - 9 * 86'400'000LL, browser);
        add("https://example.com/договор-почта", true, now, mail);
        add("https://example.com/договор", true, now, browser);
    });
    test.open();
    test.type("договор");
    test.click("chipLinks");
    test.click("chipPinned");
    choose(test, "time", 3);
    choose(test, "program", 1);
    REQUIRE(test.settled());
    CHECK(test.titles() == QStringList{"https://example.com/договор"});
    CHECK(test.child<QPushButton>("time")->text() == u"Последние 7 дней");
    CHECK(test.child<QPushButton>("program")->text() == u"Браузер");
    // One type at a time.
    test.click("chipText");
    REQUIRE(test.settled());
    CHECK_FALSE(test.child<QPushButton>("chipLinks")->isChecked());
    CHECK(test.titles() == QStringList{"договор в тексте"});
}

TEST_CASE("Time choices are local days")
{
    const QByteArray zoneBefore = qgetenv("TZ");
    const auto restore = qScopeGuard([&] { zoneBefore.isEmpty() ? qunsetenv("TZ") : qputenv("TZ", zoneBefore); ::tzset(); });
    qputenv("TZ", "Europe/Moscow");
    ::tzset();

    WindowTest test;
    const QDate today(2026, 11, 27);
    test.clock = [=] { return QDateTime(today, QTime(15, 0)); };
    prepare(test.file, [&](HistoryStore& store) {
        const auto add = [&](QDate day) { // its first and its last minute
            for (const QTime time : {QTime(0, 0), QTime(23, 59)}) {
                const QDateTime moment(day, time);
                REQUIRE(store.add(textCopy(moment.toString("d.M H:mm"), moment.toMSecsSinceEpoch())));
            }
        };
        for (const QDate day : {QDate(2026, 10, 28), QDate(2026, 10, 29), QDate(2026, 11, 2), QDate(2026, 11, 3), QDate(2026, 11, 5),
                                QDate(2026, 11, 6), QDate(2026, 11, 20), QDate(2026, 11, 21), QDate(2026, 11, 25),
                                QDate(2026, 11, 26), today, today.addDays(1)})
            add(day);
    });
    test.open();
    const auto shown = [&] {
        REQUIRE(test.settled());
        QStringList result = test.titles();
        std::ranges::reverse(result);
        return result;
    };
    CHECK(shown().size() == 24);
    choose(test, "time", 1);
    CHECK(shown() == QStringList{"27.11 0:00", "27.11 23:59"});
    choose(test, "time", 2);
    CHECK(shown() == QStringList{"26.11 0:00", "26.11 23:59"});
    choose(test, "time", 3);
    CHECK(shown() == QStringList{"21.11 0:00", "21.11 23:59", "25.11 0:00", "25.11 23:59", "26.11 0:00", "26.11 23:59", "27.11 0:00", "27.11 23:59"});
    choose(test, "time", 4);
    CHECK(shown().first() == u"29.10 0:00");
    CHECK(shown().last() == u"27.11 23:59");
    CHECK(shown().size() == 20);

    choose(test, "time", 5);
    REQUIRE(eventually([&] { return test.window->findChild<QDialog*>(); }));
    auto* dialog = test.window->findChild<QDialog*>();
    // The wrong way round, which must not matter.
    dialog->findChild<QCalendarWidget*>("firstDay")->setSelectedDate(QDate(2026, 11, 5));
    dialog->findChild<QCalendarWidget*>("lastDay")->setSelectedDate(QDate(2026, 11, 3));
    QTest::mouseClick(dialog->findChild<QPushButton*>("choose"), Qt::LeftButton);
    CHECK(shown() == QStringList{"3.11 0:00", "3.11 23:59", "5.11 0:00", "5.11 23:59"});
    CHECK(test.child<QPushButton>("time")->text() == u"3 ноября – 5 ноября");
    choose(test, "time", 0);
    CHECK(shown().size() == 24);
}

TEST_CASE("Programs to choose from")
{
    WindowTest test;
    prepare(test.file, [&](HistoryStore& store) {
        for (const auto& [text, id, name] : {std::tuple{"1", "mail", "Почта"}, {"2", "browser", "Browser & Co"}, {"3", "editor", ""}}) {
            NewEntry copy = textCopy(text);
            copy.program = Program{id, QString::fromUtf8(name)};
            REQUIRE(store.add(copy));
        }
        REQUIRE(store.add(textCopy("4"))); // unknown program
    });
    test.open();
    QMenu* menu = openMenu(test, "program");
    CHECK(textsOf(menu) == QStringList{"Все программы", "editor", "Browser && Co", "Почта"});
    menu->close();
    choose(test, "program", 2);
    REQUIRE(test.settled());
    CHECK(test.titles() == QStringList{"2"});
    choose(test, "program", 0);
    REQUIRE(test.settled());
    CHECK(test.titles().size() == 4);
    CHECK(test.child<QPushButton>("program")->text() == u"Программа");
}
