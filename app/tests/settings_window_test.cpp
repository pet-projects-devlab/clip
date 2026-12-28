#include "file_fixture.hpp"
#include "history_page.hpp"
#include "recording_window_fixture.hpp"
#include "settings_window.hpp"

#include <QDialog>
#include <QMenu>
#include <QScrollArea>

#include <catch2/generators/catch_generators.hpp>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

constexpr qint64 minute = 60'000, hour = 60 * minute, day = 24 * hour;

// The settings beside the main window, on a real history.
class SettingsTest : public RecordingWindow {
public:
    SettingsTest()
    {
        beforeOpening = [this, before = beforeOpening](HistoryService& service) {
            before(service);
            values = std::make_unique<Settings>(settingsPath());
            retention = std::make_unique<Retention>(service, recording.get(), *values, times);
        };
    }
    ~SettingsTest()
    {
        page.reset();
        retention.reset();
    }
    QString settingsPath() const { return m_folder.path() + "/clip.conf"; }
    void openSettings()
    {
        page = std::make_unique<SettingsWindow>(*retention, scheme, Wording(language), clock);
        page->show();
        REQUIRE(QTest::qWaitForWindowActive(page.get()));
        REQUIRE(eventually([&] { return retention->overview() || retention->trouble(); }));
    }
    template <class T = QWidget>
    T* part(const char* name) const
    {
        T* found = page->findChild<T*>(QString::fromLatin1(name));
        if (!found)
            FAIL("no part " << name);
        return found;
    }
    QString said(const char* name) const
    {
        const auto* label = part<QLabel>(name);
        return label->isVisible() ? label->text() : QString();
    }
    // The open question, and what it says as soon as it knows.
    QDialog* dialog() const { return qobject_cast<QDialog*>(QApplication::activeModalWidget()); }
    QString question()
    {
        REQUIRE(eventually([&] { return dialog() && !dialog()->findChild<QLabel*>("question")->text().isEmpty(); }));
        return dialog()->findChild<QLabel*>("question")->text();
    }
    void answer(const char* button)
    {
        REQUIRE(dialog());
        const QPointer<QDialog> open = dialog();
        open->findChild<QPushButton*>(QString::fromLatin1(button))->click();
        REQUIRE(eventually([&] { return !open; }));
    }
    void choose(const char* button, const QString& value)
    {
        part<QPushButton>(button)->click();
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        REQUIRE(menu);
        QStringList all;
        for (QAction* action : menu->actions()) {
            all << action->text();
            if (action->text() != value)
                continue;
            action->trigger();
            menu->close();
            return;
        }
        menu->close();
        FAIL("no choice " << value.toStdString() << " in " << all.join(", ").toStdString());
    }
    QStringList stored()
    {
        QStringList result;
        std::binary_semaphore done(0);
        service->occupy([&](HistoryStore* store) {
            result = test::titles(listed(*store));
            done.release();
        });
        done.acquire();
        result.sort();
        return result;
    }

    Retention::Times times;
    std::unique_ptr<Settings> values;
    std::unique_ptr<Retention> retention;
    std::unique_ptr<SettingsWindow> page;

private:
    QTemporaryDir m_folder;
};

const qint64 now = QDateTime::currentMSecsSinceEpoch();

} // namespace

TEST_CASE("Shorter limit names the number")
{
    SettingsTest test;
    prepare(test.file, [](HistoryStore& store) {
        for (int i = 0; i < 12; ++i)
            REQUIRE(store.add(textCopy(QString("old %1").arg(i), now - 31 * day)));
        REQUIRE(store.add(textCopy("new", now - day)));
    });
    test.open();
    test.openSettings();
    test.choose("keepEntries", "30 дней");
    CHECK(test.question() == u"Будет удалено записей: 12. Вернуть их нельзя.");
    test.answer("cancel");
    CHECK((test.values->keepRules() == KeepRules()));
    CHECK(test.part<QPushButton>("keepEntries")->text() == u"Без ограничения");
    CHECK(test.stored().size() == 13);

    test.choose("keepEntries", "30 дней");
    test.question();
    test.answer("delete");
    CHECK(eventually([&] { return test.stored() == QStringList{"new"}; }));
    CHECK((test.values->keepRules() == KeepRules{.days = 30}));
    CHECK(test.part<QPushButton>("keepEntries")->text() == u"30 дней");
}

TEST_CASE("Limit that deletes nothing")
{
    SettingsTest test;
    prepare(test.file, [](HistoryStore& store) { REQUIRE(store.add(textCopy("new", now - day))); });
    test.open();
    test.openSettings();
    test.choose("keepEntries", "30 дней");
    REQUIRE(eventually([&] { return test.values->keepRules().days == 30; }));
    CHECK_FALSE(test.dialog());
    test.choose("keepEntries", "Без ограничения");
    REQUIRE(eventually([&] { return !test.values->keepRules().days; }));
    CHECK_FALSE(test.dialog());
    CHECK(test.stored().size() == 1);
}

TEST_CASE("Pinned entries exceed the size")
{
    SettingsTest test;
    prepare(test.file, [](HistoryStore& store) {
        const qint64 id = valueOf(store.add(pictureCopy(QByteArray(3'000'000, 'x'), {10, 10}, "image/png", now)));
        REQUIRE(store.setPinned(id, true));
    });
    test.open();
    test.openSettings();
    CHECK(test.said("pinnedExceed").isEmpty());
    test.retention->setKeepRules({.bytes = 1'000'000});
    CHECK(eventually([&] { return test.said("pinnedExceed") == u"Закреплённые записи занимают больше этого размера. Они остаются."; }));
    CHECK(test.part<QPushButton>("maxSize")->text() == u"1 МБ"); // not among the choices, but in the file
    CHECK(test.stored().size() == 1);
}

TEST_CASE("Clear the last hour")
{
    SettingsTest test;
    prepare(test.file, [](HistoryStore& store) {
        REQUIRE(store.add(textCopy("again", now - 3 * hour)));
        REQUIRE(store.add(textCopy("2 hours", now - 2 * hour)));
        REQUIRE(store.add(textCopy("50 minutes", now - 50 * minute)));
        REQUIRE(store.add(textCopy("10 minutes", now - 10 * minute)));
        REQUIRE(store.setPinned(valueOf(store.add(textCopy("pinned", now - 10 * minute))), true));
        REQUIRE(store.add(textCopy("again", now - 5 * minute)));
    });
    test.open();
    test.openSettings();
    test.part<QPushButton>("clearPart")->click();
    CHECK(test.question() == u"Будет удалено записей: 3. Вернуть их нельзя.");

    SECTION("at once") {}
    SECTION("with a copy that comes while the question is open")
    {
        test.connectRecorder();
        test.copy("meanwhile");
        CHECK(eventually([&] { return test.question() == u"Будет удалено записей: 4. Вернуть их нельзя."; }));
    }
    test.answer("delete");
    CHECK(eventually([&] { return test.stored() == QStringList{"2 hours", "pinned"}; }));
}

TEST_CASE("Clear only pictures")
{
    SettingsTest test;
    const QDateTime noon(QDate(2026, 12, 27), QTime(12, 0));
    test.clock = [=] { return noon; };
    prepare(test.file, [&](HistoryStore& store) {
        const qint64 ms = noon.toMSecsSinceEpoch();
        REQUIRE(store.add(pictureCopy("one", {10, 11}, "image/png", ms - day)));
        REQUIRE(store.add(textCopy("yesterday", ms - day)));
        REQUIRE(store.add(pictureCopy("two", {20, 21}, "image/png", ms - hour)));
        REQUIRE(store.add(textCopy("today", ms - hour)));
    });
    test.open();
    test.openSettings();
    test.part<QPushButton>("clearPart")->click();
    test.question();
    test.dialog()->findChild<QPushButton*>("today")->click();
    CHECK(eventually([&] { return test.question() == u"Будет удалено записей: 2. Вернуть их нельзя."; }));
    test.dialog()->findChild<QPushButton*>("onlyPictures")->click();
    CHECK(eventually([&] { return test.question() == u"Будет удалено записей: 1. Вернуть их нельзя."; }));
    test.answer("delete");
    CHECK(eventually([&] { return test.stored().size() == 3; }));
    const QStringList left = test.stored();
    CHECK(left.filter("10").size() == 1);
    CHECK(left.filter("20").isEmpty());
}

TEST_CASE("Nothing to clear")
{
    SettingsTest test;
    prepare(test.file, [](HistoryStore& store) { REQUIRE(store.add(textCopy("new", now))); });
    test.open();
    test.openSettings();
    test.part<QPushButton>("clearPart")->click();
    test.question();
    auto* remove = test.dialog()->findChild<QPushButton*>("delete");
    CHECK(remove->isEnabled());
    test.dialog()->findChild<QPushButton*>("olderThanYear")->click();
    CHECK(eventually([&] { return test.question() == u"Удалять нечего"; }));
    CHECK_FALSE(remove->isEnabled());
    test.answer("cancel");
    CHECK(test.stored().size() == 1);
}

TEST_CASE("Days to clear")
{
    const QByteArray before = qgetenv("TZ");
    const auto restore = qScopeGuard([&] {
        before.isNull() ? qunsetenv("TZ") : qputenv("TZ", before);
        ::tzset();
    });
    qputenv("TZ", "Europe/Berlin");
    ::tzset();
    const auto length = [](QDate first, QDate last, QTime time = {13, 0}) {
        const HistoryStore::Range range = rangeFor(ClearChoice::Dates, QDateTime(last, time), first, last);
        return (*range.toMs - *range.fromMs) / hour;
    };
    CHECK(length({2026, 3, 29}, {2026, 3, 29}) == 23);
    CHECK(length({2026, 10, 25}, {2026, 10, 25}) == 25);
    CHECK(length({2026, 1, 31}, {2026, 1, 31}) == 24);
    CHECK(length({2026, 1, 31}, {2026, 2, 1}) == 48);
    const auto sinceMidnight = [](QDate date) {
        const HistoryStore::Range range = rangeFor(ClearChoice::Today, QDateTime(date, QTime(13, 0)));
        return (*range.toMs - 1 - *range.fromMs) / hour;
    };
    CHECK(sinceMidnight({2026, 3, 29}) == 12);
    CHECK(sinceMidnight({2026, 10, 25}) == 14);
    CHECK(sinceMidnight({2026, 1, 31}) == 13);
    const QDateTime moment(QDate(2026, 5, 5), QTime(1, 2));
    CHECK(rangeFor(ClearChoice::OlderThan30Days, moment).toMs == moment.toMSecsSinceEpoch() - 30 * day);
    CHECK_FALSE(rangeFor(ClearChoice::OlderThanYear, moment).fromMs);
}

TEST_CASE("Waiting entries are named")
{
    SettingsTest test;
    prepare(test.file, [](HistoryStore& store) {
        StoreAccess::database(store).exec("PRAGMA synchronous = OFF");
        for (int i = 0; i < 300; ++i)
            REQUIRE(store.add(textCopy(QString("secret %1").arg(i), now)));
    });
    test.open();
    test.service->setErasePace(50, 60'000, 100);
    test.service->failErasing(StoreError::DiskFull);
    test.openSettings();
    CHECK(test.said("waiting").isEmpty());
    test.retention->clear({});
    CHECK(eventually([&] { return test.said("waiting") == u"Скрыто, но ещё не стёрто из файла: 300. Clip стирает их в фоне."; }));
    CHECK(eventually([&] { return test.said("erasingTrouble") == u"Стереть пока не удаётся: на диске нет места. Clip попробует снова."; }));
    QStringList numbers;
    QObject::connect(test.retention.get(), &Retention::changed, test.page.get(), [&] { numbers << test.said("waiting"); });
    test.service->failErasing({});
    CHECK(eventually([&] { return test.said("waiting").isEmpty(); }, 20'000));
    CHECK(test.said("erasingTrouble").isEmpty());
    numbers.removeDuplicates();
    CHECK(numbers.size() > 2);
}

TEST_CASE("Settings survive a restart")
{
    const KeepRules rules{.days = 180, .pictureDays = 7, .entries = 10'000, .bytes = 2'000'000'000};
    SettingsTest test;
    test.open();
    test.openSettings();
    for (const auto& [button, value] : {std::pair("keepEntries", "180 дней"), std::pair("keepPictures", "7 дней"),
                                        std::pair("maxEntries", "10 000"), std::pair("maxSize", "2 ГБ")}) {
        // The Russian numbers have a narrow or a hard space.
        QString wanted = QString::fromUtf8(value);
        if (QString(button) == u"maxEntries")
            wanted = Wording(Language::Russian).number(10'000);
        const KeepRules before = test.values->keepRules();
        test.choose(button, wanted);
        REQUIRE(eventually([&] { return test.values->keepRules() != before; }));
    }
    CHECK((test.values->keepRules() == rules));
    test.page.reset();
    test.retention.reset();
    test.values = std::make_unique<Settings>(test.settingsPath());
    test.retention = std::make_unique<Retention>(*test.service, test.recording.get(), *test.values, test.times);
    test.openSettings();
    CHECK((test.retention->settings().keepRules() == rules));
    CHECK(test.part<QPushButton>("keepEntries")->text() == u"180 дней");
    CHECK(test.part<QPushButton>("keepPictures")->text() == u"7 дней");
    CHECK(test.part<QPushButton>("maxSize")->text() == u"2 ГБ");
}

TEST_CASE("Settings cannot be saved")
{
    SettingsTest test;
    test.open();
    test.openSettings();
    const QString folder = QFileInfo(test.settingsPath()).path();
    setMode(folder, 0500);
    test.choose("keepEntries", "30 дней");
    REQUIRE(eventually([&] { return test.values->keepRules().days == 30; }));
    CHECK(test.said("notSaved") == u"Настройки не удалось сохранить. Они действуют, пока Clip работает.");
    test.page->build();
    CHECK_FALSE(test.said("notSaved").isEmpty());
    setMode(folder, 0700);
    test.choose("keepPictures", "7 дней");
    REQUIRE(eventually([&] { return test.values->keepRules().pictureDays == 7; }));
    CHECK(test.said("notSaved").isEmpty());
    CHECK((Settings(test.settingsPath()).keepRules() == KeepRules{.days = 30, .pictureDays = 7}));
}

TEST_CASE("Page that is built anew")
{
    SettingsTest test;
    prepare(test.file, [](HistoryStore& store) { REQUIRE(store.add(textCopy("a", now))); });
    test.open();
    test.openSettings();
    test.service->failNext(StoreError::DiskFull);
    test.retention->clear({});
    REQUIRE(eventually([&] { return !test.said("clearingFailed").isEmpty(); }));
    test.part("maxEntries")->setFocus();
    test.page->build();
    CHECK(test.said("clearingFailed") == u"Удалить удалось не всё: на диске нет места. Попробуйте ещё раз.");
    CHECK(QApplication::focusWidget() == test.part("maxEntries"));
    QSet<QString> names;
    for (const QWidget* widget : test.page->findChildren<QWidget*>()) {
        if (widget->focusPolicy() & Qt::TabFocus) {
            INFO(widget->metaObject()->className() << ' ' << widget->objectName().toStdString());
            CHECK_FALSE(widget->objectName().isEmpty());
            CHECK_FALSE(names.contains(widget->objectName()));
            names << widget->objectName();
        }
    }
    // Forgotten when the window is closed.
    test.page->close();
    CHECK_FALSE(test.retention->clearingTrouble());
}
