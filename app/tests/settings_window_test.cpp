#include "file_fixture.hpp"
#include "history_page.hpp"
#include "recording_window_fixture.hpp"
#include "settings_window.hpp"

#include <QDialog>
#include <QLayout>
#include <QMenu>
#include <QRegularExpression>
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
            window->attach(*retention);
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
            for (const EntrySummary& entry : listed(*store))
                result << (entry.imageSize ? QString("picture %1").arg(entry.imageSize->width()) : entry.title);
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

TEST_CASE("Two limits chosen quickly")
{
    SettingsTest test;
    prepare(test.file, [](HistoryStore& store) { REQUIRE(store.add(textCopy("new", now - day))); });
    test.open();
    test.openSettings();
    {
        Occupied busy(*test.service); // so that both wait for their number
        test.choose("keepEntries", "30 дней");
        test.choose("keepPictures", "7 дней");
        busy.release();
    }
    CHECK(eventually([&] { return test.values->keepRules() == KeepRules{.days = 30, .pictureDays = 7}; }));
}

TEST_CASE("Number for a limit cannot be read")
{
    SettingsTest test;
    test.open();
    test.openSettings();
    REQUIRE(eventually([&] { return test.settled(); }));
    test.service->failNext(StoreError::Busy);
    test.choose("keepEntries", "30 дней");
    CHECK(eventually([&] { return test.said("clearingFailed") == u"Не удалось прочитать историю: история занята другой программой."; }));
    CHECK((test.values->keepRules() == KeepRules()));
    CHECK_FALSE(test.dialog());
    // The next attempt takes the sentence away.
    test.choose("keepEntries", "30 дней");
    REQUIRE(eventually([&] { return test.values->keepRules().days == 30; }));
    CHECK(test.said("clearingFailed").isEmpty());
}

TEST_CASE("Old file that stays is told")
{
    SettingsTest test;
    test.times.everyMs = 40;
    test.open();
    test.openSettings();
    CHECK(test.said("overwritingFailed").isEmpty());
    const QString old = test.file.path() + ".erasing-1";
    REQUIRE(QFile::link(test.file.path(), old));
    CHECK(eventually([&] {
        return test.said("overwritingFailed") == u"Старый файл пока не удалось перезаписать и удалить: неизвестная ошибка. Clip попробует снова.";
    }));
    REQUIRE(QFile::remove(old));
    CHECK(eventually([&] { return test.said("overwritingFailed").isEmpty(); }));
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
    QStringList left{"2 hours", "pinned"};
    SECTION("with a copy that comes while the question is open")
    {
        auto* remove = test.dialog()->findChild<QPushButton*>("delete");
        remove->setFocus();
        test.connectRecorder();
        test.copy("meanwhile");
        CHECK(eventually([&] { return test.question() == u"Будет удалено записей: 4. Вернуть их нельзя."; }));
        CHECK(remove->hasFocus());
    }
    SECTION("with an old entry that is copied again meanwhile")
    {
        test.connectRecorder();
        test.copy("2 hours"); // the history has as many entries as before
        CHECK(eventually([&] { return test.question() == u"Будет удалено записей: 4. Вернуть их нельзя."; }));
        left.removeFirst();
    }
    test.answer("delete");
    CHECK(eventually([&] { return test.stored() == left; }));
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
    CHECK(test.stored() == QStringList{"picture 10", "today", "yesterday"});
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

TEST_CASE("Everything is deleted")
{
    SettingsTest test;
    prepare(test.file, [](HistoryStore& store) {
        REQUIRE(store.add(textCopy("secret one", now)));
        REQUIRE(store.setPinned(valueOf(store.add(textCopy("secret two", now))), true));
        REQUIRE(store.add(textCopy("secret three", now)));
    });
    for (const char* name : {"history.damaged-20261201-100000.db", "history.damaged-20261202-100000.db"}) {
        QFile kept(test.file.folder() + '/' + name);
        REQUIRE(kept.open(QIODevice::WriteOnly));
        REQUIRE(kept.write("secret and damaged") > 0);
    }
    test.open();
    test.connectRecorder();
    test.press(Qt::Key_Delete); // can still be undone when the history goes
    REQUIRE(eventually([&] { return test.child("undoOffer")->isVisible(); }));
    test.openSettings();
    test.part<QPushButton>("deleteAll")->click();
    CHECK(test.question().startsWith("Удалить всю историю, вместе с закреплёнными записями?"));
    CHECK(test.question().contains("Btrfs"));
    CHECK(test.dialog()->findChild<QLabel*>("keptFiles")->text() == u"Сохранённые повреждённые файлы истории тоже будут удалены: 2.");
    CHECK(eventually([&] { return QApplication::focusWidget() == test.dialog()->findChild<QWidget*>("cancel"); }));
    test.answer("cancel");
    CHECK(test.stored().size() == 2);

    test.part<QPushButton>("deleteAll")->click();
    test.question();
    test.answer("delete");
    CHECK(eventually([&] { return test.settled() && test.list().rowCount() == 0 && test.label("message") == u"История пуста"; }));
    CHECK_FALSE(test.child("undoOffer")->isVisible());
    CHECK(eventually([&] { return !test.retention->isOverwriting() && HistoryStore::replacedFiles(test.file.path()).isEmpty(); }));
    CHECK_FALSE(test.file.allBytes().contains("secret"));
    CHECK(test.file.names().filter("damaged").isEmpty());
    CHECK(test.file.names().filter("erasing").isEmpty());
    test.copy("afterwards");
    CHECK(eventually([&] { return test.titles() == QStringList{"afterwards"}; }));
    CHECK(test.said("deletingFailed").isEmpty());
}

TEST_CASE("Deleting everything that fails is told")
{
    SettingsTest test;
    prepare(test.file, [](HistoryStore& store) { REQUIRE(store.add(textCopy("kept", now))); });
    OtherProcess other(test.file.path(), "BEGIN; SELECT count(*) FROM entry");
    test.open();
    other.begin();
    test.openSettings();
    test.part<QPushButton>("deleteAll")->click();
    test.question();
    test.answer("delete");
    CHECK(eventually([&] { return test.said("deletingFailed") == u"Не удалось удалить историю: история занята другой программой"; }, 10'000));
    CHECK(eventually([&] { return test.titles() == QStringList{"kept"}; }));
    other.finish();
    CHECK(eventually([&] { return test.part("deleteAll")->isEnabled(); }));
}

TEST_CASE("Settings when the history cannot be opened")
{
    SettingsTest test;
    prepare(test.file, [](HistoryStore& store) {
        for (int i = 0; i < 30; ++i)
            REQUIRE(store.add(textCopy(QString("entry %1 ").arg(i) + QString(20'000, u'x'), now)));
    });
    SECTION("because it belongs to a newer Clip")
    {
        Database(test.file.path(), SQLITE_OPEN_READWRITE).exec("PRAGMA user_version = 99");
        test.create();
        test.openSettings();
        CHECK(eventually([&] { return test.said("size") == u"История создана более новой версией Clip. Обновите Clip."; }));
        CHECK_FALSE(test.part("deleteAll")->isEnabled());
    }
    SECTION("because it is damaged")
    {
        test.open();
        std::atomic<bool> isForgotten = false;
        test.service->occupy([&](HistoryStore* store) {
            StoreAccess::database(*store).exec("PRAGMA shrink_memory");
            isForgotten = true;
        });
        REQUIRE(eventually([&] { return isForgotten.load(); }));
        overwrite(test.file.path(), 4'096, QByteArray(bytesOf(test.file.path()).size() - 4'096, '\xff'));
        test.openSettings();
        CHECK(eventually([&] { return test.said("size") == u"История повреждена."; }));
        CHECK(test.part("deleteAll")->isEnabled());
    }
    CHECK_FALSE(test.part("clearPart")->isEnabled());
    test.choose("keepEntries", "30 дней");
    CHECK(eventually([&] { return test.values->keepRules().days == 30; }));
}

TEST_CASE("Settings with the keyboard alone")
{
    SettingsTest test;
    prepare(test.file, [](HistoryStore& store) {
        REQUIRE(store.add(textCopy("older", now - 101 * day)));
        REQUIRE(store.add(textCopy("old", now - 100 * day)));
        REQUIRE(store.add(textCopy("new", now)));
    });
    test.open();
    test.openSettings();
    REQUIRE(eventually([&] { return test.part("deleteAll")->isEnabled(); }));
    // Everything once around, in the order seen.
    QStringList order;
    int lastTop = -1;
    for (int i = 0; i < 20; ++i) {
        QWidget* focused = QApplication::focusWidget();
        REQUIRE(focused);
        if (order.contains(focused->objectName()))
            break;
        order << focused->objectName();
        INFO(focused->objectName().toStdString());
        CHECK_FALSE((focused->accessibleName().isEmpty() && qobject_cast<QPushButton*>(focused)->text().isEmpty()));
        const int top = focused->mapTo(test.page.get(), QPoint()).y();
        if (order.size() > 2)
            CHECK(top > lastTop);
        lastTop = top;
        const auto* ring = test.page->findChild<FocusRing*>();
        CHECK(ring->isVisible());
        CHECK(ring->geometry().contains(QRect(focused->mapTo(test.page.get(), QPoint()), focused->size())));
        test.press(Qt::Key_Tab);
    }
    CHECK(order == QStringList{"historyItem", "keepEntries", "keepPictures", "maxEntries", "maxSize", "clearPart", "deleteAll"});

    const auto goTo = [&](const char* name) {
        for (int i = 0; i < 20 && QApplication::focusWidget()->objectName() != QLatin1StringView(name); ++i)
            test.press(Qt::Key_Tab);
        REQUIRE(QApplication::focusWidget()->objectName() == QLatin1StringView(name));
    };
    goTo("maxEntries");
    test.press(Qt::Key_Space);
    REQUIRE(eventually([] { return QApplication::activePopupWidget() != nullptr; }));
    for (int i = 0; i < 3; ++i) // from "no limit" down to the last one
        QTest::keyClick(QApplication::activePopupWidget(), Qt::Key_Down);
    QTest::keyClick(QApplication::activePopupWidget(), Qt::Key_Return);
    REQUIRE(eventually([&] { return test.values->keepRules().entries == 1'000; }));

    goTo("clearPart");
    test.press(Qt::Key_Return);
    test.question();
    CHECK(eventually([&] { return QApplication::focusWidget() == test.dialog()->findChild<QWidget*>("cancel"); }));
    test.press(Qt::Key_Escape); // the question first
    REQUIRE(eventually([&] { return !test.dialog() && test.page->isActiveWindow(); }));
    CHECK(test.page->isVisible());
    test.press(Qt::Key_Return);
    test.question();
    REQUIRE(eventually([&] { return test.dialog()->isActiveWindow(); }));
    goTo("olderThan30Days");
    test.press(Qt::Key_Space);
    REQUIRE(eventually([&] { return test.question() == u"Будет удалено записей: 2. Вернуть их нельзя."; }));
    goTo("delete");
    test.press(Qt::Key_Return);
    CHECK(eventually([&] { return test.stored() == QStringList{"new"}; }));
    REQUIRE(eventually([&] { return test.page->isActiveWindow(); }));
    test.press(Qt::Key_Escape);
    CHECK_FALSE(test.page->isVisible());
}

TEST_CASE("Settings in both languages and themes")
{
    const QFont before = QApplication::font();
    const auto restore = qScopeGuard([&] { QApplication::setFont(before); });
    const int textSize = GENERATE(15, 30);
    QFont font = before;
    font.setPixelSize(textSize);
    QApplication::setFont(font);
    SettingsTest test;
    test.language = GENERATE(Language::Russian, Language::English);
    const bool isDark = GENERATE(false, true);
    test.scheme.set(isDark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
    prepare(test.file, [](HistoryStore& store) {
        REQUIRE(store.setPinned(valueOf(store.add(textCopy("pinned", now))), true));
        REQUIRE(store.add(textCopy("a", now)));
    });
    test.open();
    test.service->failErasing(StoreError::DiskFull);
    test.service->setErasePace(20, 60'000, 60'000);
    test.openSettings();
    test.page->resize(test.page->minimumSize());
    // With all lines that can appear.
    test.retention->setKeepRules({.bytes = 1'000'000});
    test.retention->clear({});
    REQUIRE(eventually([&] { return !test.said("erasingTrouble").isEmpty(); }));
    test.service->failNext(StoreError::DiskFull);
    test.retention->clear({});
    REQUIRE(eventually([&] { return !test.said("clearingFailed").isEmpty(); }));
    QTest::qWait(100);

    const auto check = [=](QWidget* window) {
        for (QWidget* widget : window->findChildren<QWidget*>()) {
            const auto* label = qobject_cast<QLabel*>(widget);
            const auto* button = qobject_cast<Button*>(widget);
            if (!widget->isVisible() || (!label && !button))
                continue;
            INFO(widget->objectName().toStdString() << " " << (label ? label->text() : button->text()).toStdString());
            if (label && label->wordWrap()) {
                CHECK(label->height() >= label->heightForWidth(label->width()));
                for (const QString& word : label->text().split(QRegularExpression("[ /]"))) // a path breaks behind a slash
                    CHECK(label->fontMetrics().horizontalAdvance(word) <= label->width());
            } else {
                CHECK(widget->width() >= widget->sizeHint().width());
                CHECK(widget->height() >= widget->sizeHint().height());
            }
            if (button)
                CHECK(button->isWholeLabelShown());
            const QWidget* parent = widget->parentWidget();
            const QRect place = widget->geometry();
            CAPTURE(textSize, place.x(), place.y(), place.width(), place.height(), parent->width(), parent->height(), window->width(), window->height());
            CHECK(parent->rect().contains(place));
        }
    };
    check(test.page.get());
    const auto* page = test.page->findChild<QScrollArea*>("page");
    CHECK(page->widget()->width() <= page->viewport()->width()); // it only scrolls down
    const QColor back = page->viewport()->grab().toImage().pixelColor(5, 5);
    CHECK(back == coloursOf(isDark).win);
    for (const char* button : {"clearPart", "deleteAll"}) {
        test.part<QPushButton>(button)->click();
        test.question();
        // It grows with the sentence, and the display answers later.
        CHECK(eventually([&] { return test.dialog()->height() >= test.dialog()->layout()->totalHeightForWidth(test.dialog()->width()); }));
        QTest::qWait(50);
        check(test.dialog());
        test.answer("cancel");
    }
}
