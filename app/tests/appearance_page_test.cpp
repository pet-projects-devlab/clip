#include "appearance_page.hpp"
#include "cut_off.hpp"
#include "settings_fixture.hpp"
#include "words_shown.hpp"

#include <QProcess>
#include <QScopeGuard>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QTextEdit>
#include <QWindow>

#include <catch2/generators/catch_generators.hpp>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

// The settings window, with the choices applied as the program does it.
class AppearanceTest : public SettingsTest {
public:
    void openPage(SettingsPage shown = SettingsPage::Appearance)
    {
        open();
        QObject::connect(values.get(), &Settings::changed, window.get(), [this] {
            const LanguageChoice chosen = values->appearance().language;
            wording->setLanguage(chosen == LanguageChoice::English ? Language::English : Language::Russian);
            scheme.choose(values->appearance());
        });
        openSettings(shown);
    }
    template <class Change>
    void change(Change change)
    {
        Appearance appearance = values->appearance();
        change(appearance);
        values->setAppearance(appearance);
    }
    // What a button offers, the present choice in brackets.
    QStringList offered(const char* name)
    {
        part<QPushButton>(name)->click();
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        REQUIRE(menu);
        QStringList result;
        for (const QAction* action : menu->actions())
            result << (action->isChecked() ? "[" + action->text() + "]" : action->text());
        menu->close();
        return result;
    }
    QScrollBar* scrolling() const { return part<QScrollArea>("page")->verticalScrollBar(); }
    void setInTheWay() const // of the settings file
    {
        QFile::remove(settingsPath());
        REQUIRE(QDir().mkpath(settingsPath() + "/in the way"));
    }
};

QString focused() { return QApplication::focusWidget() ? QApplication::focusWidget()->objectName() : QString(); }

// How often the window has got new contents.
class Built : public QObject {
public:
    explicit Built(QWidget* window) { window->installEventFilter(this); }
    int times = 0;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() == QEvent::ChildAdded && static_cast<QChildEvent*>(event)->child()->isWidgetType())
            ++times;
        return QObject::eventFilter(watched, event);
    }
};

} // namespace

TEST_CASE("Appearance page with its defaults")
{
    AppearanceTest test;
    test.openPage();
    REQUIRE_FALSE(QFile::exists(test.settingsPath()));
    CHECK(test.part<QRadioButton>("themeSystem")->isChecked());
    QStringList themes;
    for (const QRadioButton* card : test.page->findChildren<QRadioButton*>())
        themes << card->text();
    CHECK(themes == QStringList{"Как в системе", "Светлая", "Тёмная"});
    CHECK(test.offered("language") == QStringList{"[Как в системе]", "Русский", "English"});
    CHECK(test.offered("textSize") == QStringList{"Мелкий", "[Обычный]", "Крупный"});
    CHECK(test.offered("density") == QStringList{"[Просторная]", "Компактная"});
    CHECK(test.offered("quickEntries") == QStringList{"12", "[32]", "64", "100"});
    for (const char* name : {"language", "textSize", "density", "quickEntries"}) {
        INFO(name);
        CHECK(test.offered(name).contains("[" + test.part<QPushButton>(name)->text() + "]"));
    }
    CHECK(test.part<Switch>("rowDetails")->isChecked());
    CHECK(test.part<Switch>("showPreview")->isChecked());
    // Nothing else, so no accent colour either.
    QStringList rows;
    for (const QLabel* label : test.part<QScrollArea>("page")->findChildren<QLabel*>()) {
        if (label->isVisible())
            rows << label->text();
    }
    CHECK(rows == QStringList{"Внешний вид", "Изменения видны сразу.", "Тема", "Язык", "Размер текста", "Плотность списка", "Записей в окне быстрой вставки",
                              "Показывать программу и время под записью", "Показывать панель просмотра"});
    CHECK_FALSE(QFile::exists(test.settingsPath())); // looking writes nothing
}

TEST_CASE("Appearance page with the keyboard alone")
{
    AppearanceTest test;
    test.openPage(SettingsPage::General);
    const auto goTo = [&](const QString& name) {
        for (int i = 0; i < 30 && focused() != name; ++i)
            test.press(Qt::Key_Tab);
        REQUIRE(focused() == name);
    };
    const auto isNamed = [&](const QString& name) {
        INFO(focused().toStdString());
        return eventually([&] { return QApplication::focusWidget() && QApplication::focusWidget()->accessibleName() == name; });
    };
    const auto next = [&] { // one further in the list that is open
        REQUIRE(eventually([] { return QApplication::activePopupWidget() != nullptr; }));
        QTest::keyClick(QApplication::activePopupWidget(), Qt::Key_Down);
        QTest::keyClick(QApplication::activePopupWidget(), Qt::Key_Return);
    };
    goTo("appearanceItem");
    test.press(Qt::Key_Space);
    REQUIRE(eventually([&] { return test.page->findChild<QWidget*>("themeSystem") != nullptr; }));
    QTest::qWait(50);

    // Once around in the order seen.
    QStringList order;
    int lowest = -1;
    for (int i = 0; i < 30 && !order.contains(focused()); ++i) {
        const QWidget* widget = QApplication::focusWidget();
        INFO(focused().toStdString());
        order << focused();
        const auto* ring = test.page->findChild<FocusRing*>();
        CHECK(ring->isVisible());
        CHECK(ring->geometry().contains(QRect(widget->mapTo(test.page.get(), QPoint()), widget->size())));
        if (!focused().endsWith("Item")) {
            const int top = widget->mapTo(test.page.get(), QPoint()).y() + test.scrolling()->value();
            CHECK(top > lowest);
            lowest = top;
        }
        test.press(Qt::Key_Tab);
    }
    CHECK(order == QStringList{"appearanceItem", "themeSystem", "language", "textSize", "density", "quickEntries", "rowDetails", "showPreview", "generalItem",
                               "historyItem", "hotkeysItem", "privacyItem"});

    goTo("themeSystem");
    CHECK(isNamed("Тема: Как в системе"));
    test.press(Qt::Key_Right);
    CHECK(isNamed("Тема: Светлая"));
    CHECK(test.values->appearance().theme == Theme::Light);
    test.press(Qt::Key_Right);
    CHECK(isNamed("Тема: Тёмная"));
    CHECK(test.values->appearance().theme == Theme::Dark);
    goTo("quickEntries");
    CHECK(isNamed("Записей в окне быстрой вставки: 32"));
    test.press(Qt::Key_Space);
    next();
    CHECK(isNamed("Записей в окне быстрой вставки: 64"));
    goTo("rowDetails");
    CHECK(isNamed("Показывать программу и время под записью: включено"));
    test.press(Qt::Key_Space);
    CHECK(isNamed("Показывать программу и время под записью: выключено"));
    goTo("showPreview");
    test.press(Qt::Key_Space);
    CHECK(isNamed("Показывать панель просмотра: выключено"));
    goTo("density");
    test.press(Qt::Key_Return);
    next();
    CHECK(isNamed("Плотность списка: Компактная"));
    goTo("textSize");
    test.press(Qt::Key_Return);
    next();
    CHECK(isNamed("Размер текста: Крупный"));
    goTo("language");
    test.press(Qt::Key_Return);
    next();
    CHECK(isNamed("Язык: Русский"));
    test.press(Qt::Key_Return);
    next();
    CHECK(isNamed("Language: English"));
    CHECK(focused() == u"language");
    const Appearance wanted{.theme = Theme::Dark, .language = LanguageChoice::English, .textSize = TextSize::Large, .density = Density::Compact,
                            .quickEntries = 64, .hasRowDetails = false, .hasPreview = false};
    CHECK(test.values->appearance() == wanted);
    CHECK(Settings(test.settingsPath()).appearance() == wanted);
    test.press(Qt::Key_Escape);
    CHECK_FALSE(test.page->isVisible());
}

TEST_CASE("Settings window keeps its place")
{
    AppearanceTest test;
    test.openPage();
    test.page->resize(test.page->minimumSize());
    QTest::qWait(50);
    REQUIRE(test.scrolling()->maximum() > 0);
    const auto isInView = [&] {
        const QWidget* widget = QApplication::focusWidget();
        const auto* area = test.part<QScrollArea>("page");
        return area->viewport()->rect().contains(QRect(widget->mapTo(area->viewport(), QPoint()), widget->size()));
    };
    const auto choose = [&](const char* name, Qt::Key way) {
        test.press(Qt::Key_Space);
        REQUIRE(eventually([] { return QApplication::activePopupWidget() != nullptr; }));
        const QPointer<QWidget> before = test.part(name);
        QTest::keyClick(QApplication::activePopupWidget(), way);
        QTest::keyClick(QApplication::activePopupWidget(), Qt::Key_Return);
        REQUIRE(eventually([&] { return !before; })); // it is built anew
        QTest::qWait(50);
    };
    const QSize size = test.page->size();
    test.part("language")->setFocus(Qt::TabFocusReason);
    test.scrolling()->setValue(test.scrolling()->maximum());
    REQUIRE(isInView());
    const int place = test.scrolling()->value();

    choose("language", Qt::Key_Up); // from "as in the system" around to the last one
    CHECK(test.values->appearance().language == LanguageChoice::English);
    CHECK(test.page->windowTitle() == Wording(Language::English)(text::settingsTitle));
    CHECK(inWrongLanguage(saidIn(*test.page), Language::English) == QStringList());
    CHECK(focused() == u"language");
    CHECK(isInView());
    CHECK(test.scrolling()->value() == place);
    CHECK(test.page->size() == size);

    test.press(Qt::Key_Tab);
    REQUIRE(focused() == u"textSize");
    REQUIRE(isInView());
    const int placeNow = test.scrolling()->value();
    choose("textSize", Qt::Key_Down);
    CHECK(test.values->appearance().textSize == TextSize::Large);
    CHECK(focused() == u"textSize");
    CHECK(isInView());
    CHECK(test.scrolling()->value() == placeNow);
    CHECK(test.page->minimumWidth() > size.width());
    CHECK(test.page->size() == test.page->minimumSize());
    checkLook(test.page.get());

    choose("textSize", Qt::Key_Up);
    CHECK(test.values->appearance().textSize == TextSize::Normal);
    CHECK(test.page->size().width() > size.width()); // it does not shrink by itself
    checkLook(test.page.get());
}

TEST_CASE("Several choices build the settings window once")
{
    AppearanceTest test;
    test.openPage();
    Built built(test.page.get());
    test.change([](Appearance& appearance) { appearance.language = LanguageChoice::English; });
    test.change([](Appearance& appearance) { appearance.textSize = TextSize::Large; });
    test.change([](Appearance& appearance) { appearance.density = Density::Compact; });
    test.scheme.set(Qt::ColorScheme::Dark); // just before it is built
    CHECK(built.times == 0);
    REQUIRE(eventually([&] { return built.times > 0; }));
    QTest::qWait(100);
    CHECK(built.times == 1);
    CHECK(inWrongLanguage(saidIn(*test.page), Language::English) == QStringList());
    CHECK(test.part<QPushButton>("language")->text() == u"English");
    CHECK(test.part<QPushButton>("textSize")->text() == u"Large");
    CHECK(test.part<QPushButton>("density")->text() == u"Compact");
    CHECK(test.part<QScrollArea>("page")->viewport()->grab().toImage().pixelColor(5, 5) == coloursOf(true).win);
    CHECK(test.page->updatesEnabled());
    checkLook(test.page.get());

    // The theme alone and what only other windows show need nothing new.
    test.scheme.set(Qt::ColorScheme::Light);
    test.change([](Appearance& appearance) { appearance.quickEntries = 12; });
    QTest::qWait(100);
    CHECK(built.times == 1);
    CHECK(test.part<QPushButton>("quickEntries")->text() == u"12");
}

TEST_CASE("Appearance that is not on offer or not saved")
{
    AppearanceTest test;
    {
        REQUIRE(QDir().mkpath(QFileInfo(test.settingsPath()).path()));
        QFile file(test.settingsPath());
        REQUIRE(file.open(QIODevice::WriteOnly));
        file.write("[appearance]\nquickEntries=50\ntheme=purple\n");
    }
    test.openPage();
    CHECK(test.part<QPushButton>("quickEntries")->text() == u"32");
    CHECK(test.part<QRadioButton>("themeSystem")->isChecked());
    CHECK(test.said("notSaved").isEmpty());

    test.setInTheWay();
    test.choose("density", "Компактная");
    CHECK(test.values->appearance().density == Density::Compact);
    CHECK(test.part<QPushButton>("density")->text() == u"Компактная");
    CHECK(test.said("notSaved") == u"Настройки не удалось сохранить. Они действуют, пока Clip работает.");
    test.change([](Appearance& appearance) { appearance.language = LanguageChoice::English; });
    CHECK(eventually([&] { return test.part<QPushButton>("density")->text() == u"Compact"; }));
    CHECK(test.said("notSaved") == Wording(Language::English)(text::settingsNotSaved));
}

TEST_CASE("Other pages keep what they offered")
{
    AppearanceTest test;
    prepare(test.file, [](HistoryStore& store) { REQUIRE(store.add(textCopy("a"))); });
    test.openPage(SettingsPage::Privacy);
    test.values->exclude({.name = "Notes", .ids = {"org.example.notes"}});
    const auto isExcluded = [&] { return app::isExcluded(test.values->exclusions(), "org.example.notes"); };
    REQUIRE(eventually([&] { return test.page->findChild<QPushButton*>("remove:org.example.notes") != nullptr; }));
    test.part<QPushButton>("remove:org.example.notes")->click();
    REQUIRE_FALSE(isExcluded());
    test.part<QPushButton>("moreLimits")->click();
    const auto limits = [&] {
        qsizetype shown = 0;
        for (const QLabel* label : test.page->findChildren<QLabel*>("limit"))
            shown += label->isVisible() ? 1 : 0;
        return shown;
    };
    const qsizetype all = limits();
    REQUIRE(all > 0);
    test.service->failNext(StoreError::DiskFull);
    test.retention->clear({});
    REQUIRE(eventually([&] { return test.retention->clearingTrouble().has_value(); }));
    test.setInTheWay();

    test.change([](Appearance& appearance) { appearance.language = LanguageChoice::English; });
    test.change([](Appearance& appearance) { appearance.textSize = TextSize::Large; });
    QTest::qWait(100);
    const Wording english(Language::English);
    const auto isEnglish = [&] { return inWrongLanguage(saidIn(*test.page), Language::English) == QStringList(); };
    CHECK(test.part<QPushButton>("putBack:org.example.notes")->isVisible());
    CHECK(limits() == all);
    CHECK(test.said("notSaved") == english(text::settingsNotSaved));
    CHECK(isEnglish());
    test.page->showPage(SettingsPage::History);
    QTest::qWait(50);
    CHECK(test.said("clearingFailed") == english(text::clearingFailed, english(reasonOf(StoreError::DiskFull))));
    CHECK(test.said("notSaved") == english(text::settingsNotSaved));
    CHECK(isEnglish());
    test.page->showPage(SettingsPage::Privacy);

    SECTION("put back")
    {
        test.part<QPushButton>("putBack:org.example.notes")->click();
        CHECK(isExcluded());
    }
    SECTION("closed and opened again")
    {
        test.page->close();
        test.openSettings(SettingsPage::Privacy);
        CHECK_FALSE(test.page->findChild<QPushButton*>("putBack:org.example.notes"));
        CHECK(limits() == 0);
        CHECK(test.said("notSaved") == english(text::settingsNotSaved));
        test.page->showPage(SettingsPage::History);
        CHECK(test.said("clearingFailed").isEmpty());
        CHECK_FALSE(isExcluded());
    }
}

namespace {

QSize screenSize() { return QGuiApplication::primaryScreen()->size(); }

// Main window and page in every combination, each changed in place. The scaling of the screen is that of this process.
void checkEverySize(int fontSize)
{
    QFont font = QApplication::font();
    font.setPixelSize(fontSize);
    QApplication::setFont(font);
    AppearanceTest test;
    // The longest thing that can be said of a file.
    test.outside.lookUp = [](const QByteArray&) { return FileFacts{FileFacts::Found::Yes, false, 123'456'789, 1'800'000'000'000}; };
    prepare(test.file, [](HistoryStore& store) { fillWithEachKind(store); });
    test.openPage();
    test.window->activateWindow();
    REQUIRE(test.settled());
    const double scale = test.window->devicePixelRatio();
    const auto checkFits = [&](QWidget* window, QSize smallest, const std::function<QStringList()>& findCutOff) {
        window->setMinimumSize(smallest);
        window->resize(smallest);
        // The display answers later.
        const bool isRight = eventually([&] { return window->size() == smallest && findCutOff().isEmpty(); }, 1'500);
        if (!isRight) {
            window->grab().save(QString("cut-off-%1-%2.png").arg(std::lround(scale * 100)).arg(window->objectName()));
            CHECK(window->size() == smallest);
            CHECK(findCutOff() == QStringList());
        }
    };
    const auto* area = [&] { return test.part<QScrollArea>("page"); }();
    for (const LanguageChoice language : {LanguageChoice::Russian, LanguageChoice::English}) {
        for (const TextSize textSize : {TextSize::Normal, TextSize::Small, TextSize::Large}) {
            for (const Density density : {Density::Spacious, Density::Compact}) {
                const Appearance now{.language = language, .textSize = textSize, .density = density};
                INFO("font " << fontSize << ", scaling " << scale << ", language " << int(language) << ", text size " << int(textSize) << ", density " << int(density));
                test.values->setAppearance(now);
                QList<QSize> rooms{roomFor(*test.window)};
                CHECK(test.window->minimumSize() == leastWindowSize(test.scheme.look(), 800, 500, rooms.first())); // it fits on the screen
                if (scale == 2)
                    rooms << QSize(900, 490);
                for (const QSize& room : rooms) {
                    INFO("room " << room.width() << " x " << room.height());
                    for (int row = 0; row < test.list().rowCount(); ++row) {
                        test.view()->setCurrentIndex(test.list().index(row));
                        INFO("entry " << test.selected().toStdString());
                        REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
                        checkFits(test.window.get(), leastWindowSize(test.scheme.look(), 800, 500, room), [&] { return cutOffInMain(*test.window); });
                        // It scrolls only where the screen has no room for the window that large text needs.
                        if (textSize != TextSize::Large || scale != 2)
                            CHECK(eventually([&] { return test.child<QScrollArea>("previewScroll")->verticalScrollBar()->maximum() == 0; }, 1'000));
                    }
                    area = test.part<QScrollArea>("page");
                    checkFits(test.page.get(), leastWindowSize(test.scheme.look(), 760, 480, room), [&] {
                        area = test.part<QScrollArea>("page");
                        QStringList wrong = cutOff(*area->widget());
                        if (area->widget()->width() > area->viewport()->width())
                            wrong << "the page is wider than its window";
                        for (const char* item : {"generalItem", "historyItem", "hotkeysItem", "privacyItem", "appearanceItem"}) {
                            if (!test.part<Button>(item)->isWholeLabelShown())
                                wrong << item;
                        }
                        return wrong;
                    });
                }
            }
        }
    }
    if (fontSize == 15) { // to be looked at: large, at the end in English
        for (int row = 0; row < test.list().rowCount(); ++row) {
            test.view()->setCurrentIndex(test.list().index(row));
            REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
            QTest::qWait(100);
            test.window->grab().save(QString("size-%1-main-%2.png").arg(std::lround(scale * 100)).arg(row));
        }
        test.page->grab().save(QString("size-%1-page.png").arg(std::lround(scale * 100)));
    }
}

} // namespace

// At 100, 125 and 200 percent, each in a process and on a screen of its own.
TEST_CASE("Nothing is cut off in any size")
{
    const char* const marker = "CLIP_TEST_SCREEN";
    if (qEnvironmentVariableIsSet(marker)) {
        const QSize wanted = QSizeF(QSizeF(1'920, 1'080) / qgetenv("QT_SCALE_FACTOR").toDouble()).toSize();
        REQUIRE(screenSize() == wanted);
        const QFont before = QApplication::font();
        for (const int size : {11, 14, 15})
            checkEverySize(size);
        QApplication::setFont(before);
        return;
    }
    const QString script = R"(openbox --startup "touch $0/openbox" >/dev/null 2>&1 &
for ((i = 0; i < 100; i++)); do [ -e "$0/openbox" ] && break; sleep 0.1; done
exec "$1" "Nothing is cut off in any size")";
    std::vector<std::unique_ptr<QProcess>> all;
    const QTemporaryDir folder;
    int number = 201;
    for (const char* scale : {"1", "1.25", "2"}) {
        const QString home = folder.filePath(QString::number(number));
        REQUIRE(QDir().mkpath(home));
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert(marker, "1");
        environment.insert("QT_SCALE_FACTOR", scale);
        auto& process = all.emplace_back(std::make_unique<QProcess>());
        process->setProcessEnvironment(environment);
        process->setProcessChannelMode(QProcess::MergedChannels);
        process->start("xvfb-run", {"-n", QString::number(number++), "-s", "-screen 0 1920x1080x24", "bash", "-c", script, home, QCoreApplication::applicationFilePath()});
        REQUIRE(process->waitForStarted());
    }
    for (const auto& process : all) {
        CHECK(process->waitForFinished(280'000));
        INFO(process->readAll().toStdString());
        CHECK(process->exitStatus() == QProcess::NormalExit);
        CHECK(process->exitCode() == 0);
    }
}

namespace {

// The bars in the preview that can be moved up and down.
QStringList barsIn(const QScrollArea* preview)
{
    QStringList result;
    for (const QScrollBar* bar : preview->findChildren<QScrollBar*>()) {
        if (bar->orientation() == Qt::Vertical && bar->isVisible() && bar->maximum() > 0)
            result << bar->parentWidget()->parentWidget()->objectName();
    }
    return result;
}

} // namespace

TEST_CASE("Preview that is too low scrolls as one")
{
    const QFont before = QApplication::font();
    const auto restore = qScopeGuard([&] { QApplication::setFont(before); });
    QFont font = before;
    font.setPixelSize(15);
    QApplication::setFont(font);
    AppearanceTest test;
    test.outside.lookUp = [](const QByteArray&) { return FileFacts{FileFacts::Found::Yes, false, 123'456'789, 1'800'000'000'000}; };
    QStringList lines;
    for (int i = 0; i < 200; ++i)
        lines << QString("line %1").arg(i);
    prepare(test.file, [&](HistoryStore& store) {
        fillWithEachKind(store);
        QList<FileDetails> files;
        for (int i = 0; i < 30; ++i)
            files << FileDetails{"file:///home/u/" + QByteArray::number(i) + ".txt", false, 1'000, 1'000};
        REQUIRE(store.add(fileCopy(files)));
        REQUIRE(store.add(formattedCopy(lines.join('\n'), "<p>" + lines.join("</p><p>").toUtf8() + "</p>")));
    });
    test.scheme.choose({.textSize = TextSize::Large});
    test.open();
    const auto* preview = test.child<QScrollArea>("previewScroll");
    QScrollBar* const bar = preview->verticalScrollBar();
    const auto choose = [&](int row) {
        test.view()->setCurrentIndex(test.list().index(row));
        REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
        QTest::qWait(50);
    };
    const auto isInView = [&](const QWidget* widget) {
        return preview->viewport()->rect().contains(QRect(widget->mapTo(preview->viewport(), QPoint()), widget->size()));
    };
    REQUIRE(test.list().rowCount() == 6);
    constexpr int longText = 0, manyFiles = 1, oneFile = 3;

    // With enough room each scrolls by itself, as ever.
    for (const auto& [row, name] : {std::pair(longText, "previewText"), std::pair(manyFiles, "fileList")}) {
        choose(row);
        CHECK(barsIn(preview) == QStringList{name});
        CHECK(bar->maximum() == 0);
    }

    test.window->setMinimumSize(900, 490);
    test.window->resize(900, 490);
    REQUIRE(eventually([&] { return test.window->size() == QSize(900, 490); }));
    for (int row = 0; row < 6; ++row) {
        INFO("row " << row);
        choose(row);
        CHECK(cutOffInMain(*test.window) == QStringList());
        CHECK(barsIn(preview).size() <= 1);
        CHECK((bar->maximum() == 0 || barsIn(preview) == QStringList{"previewScroll"}));
        CHECK(bar->value() == 0);
        bar->setValue(bar->maximum()); // the next one begins at the top all the same
    }

    // The wheel over the text moves all of it, and so do the keys in it.
    choose(longText);
    REQUIRE(bar->maximum() > 1'000);
    auto* text = test.child<QTextEdit>("previewText");
    // As from a real mouse, because only then it goes on to what is around the text.
    const QPoint place = preview->viewport()->mapTo(test.window.get(), preview->viewport()->rect().center() + QPoint(0, 40));
    REQUIRE(text->isAncestorOf(test.window->childAt(place)));
    QTest::wheelEvent(test.window->windowHandle(), place, {0, -120});
    CHECK(eventually([&] { return bar->value() > 0; }));
    CHECK(text->verticalScrollBar()->value() == 0);
    text->setFocus();
    bar->setValue(0);
    test.press(Qt::Key_PageDown);
    CHECK(bar->value() == bar->pageStep());
    test.press(Qt::Key_End, Qt::ControlModifier);
    CHECK(bar->value() > bar->maximum() - preview->height());
    // Tab brings back what is out of view.
    for (int i = 0; i < 40 && QApplication::focusWidget()->objectName() != u"pin"; ++i)
        test.press(Qt::Key_Tab);
    REQUIRE(QApplication::focusWidget()->objectName() == u"pin");
    CHECK(isInView(test.child("pin")));
    CHECK(isInView(test.child("delete")));

    // The arrows in the list of files keep the chosen one in view.
    choose(manyFiles);
    auto* files = test.child<FileList>("fileList");
    files->setFocus();
    for (int i = 0; i < 29; ++i)
        test.press(Qt::Key_Down);
    CHECK(files->currentIndex().row() == 29);
    const QRect chosen = files->visualRect(files->currentIndex());
    CHECK(preview->viewport()->rect().contains(QRect(files->viewport()->mapTo(preview->viewport(), chosen.topLeft()), chosen.size())));

    // What cannot be moved by its own keys has a stop for them.
    choose(oneFile);
    REQUIRE(bar->maximum() > 0);
    test.child<QScrollArea>("previewScroll")->setFocus(Qt::TabFocusReason);
    REQUIRE(QApplication::focusWidget() == preview);
    test.press(Qt::Key_End);
    test.press(Qt::Key_PageDown);
    CHECK(bar->value() > 0);

    test.window->resize(1'150, 750);
    CHECK(eventually([&] { return bar->maximum() == 0; }));
    CHECK(preview->focusPolicy() == Qt::NoFocus);
}

namespace {

// The main window with large text and so low that its preview scrolls as one.
class LowPreview {
public:
    explicit LowPreview(const std::function<void(HistoryStore&)>& fill, QSize size = {900, 420}) : m_before(QApplication::font())
    {
        QFont font = m_before;
        font.setPixelSize(15);
        QApplication::setFont(font);
        prepare(test.file, fill);
        test.scheme.choose({.textSize = TextSize::Large});
        test.open();
        preview = test.child<QScrollArea>("previewScroll");
        resize(size);
    }
    ~LowPreview() { QApplication::setFont(m_before); }
    void resize(QSize size)
    {
        test.window->setMinimumSize(size);
        test.window->resize(size);
        REQUIRE(eventually([&] { return test.window->size() == size; }));
        settle();
    }
    void settle()
    {
        REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
        QTest::qWait(50);
    }
    void choose(int row)
    {
        test.view()->setCurrentIndex(test.list().index(row));
        settle();
    }
    int scrolled() const { return preview->verticalScrollBar()->value(); }
    bool shows(const QWidget* widget, const QRect& area) const
    {
        return preview->viewport()->rect().contains(QRect(widget->mapTo(preview->viewport(), area.topLeft()), area.size()));
    }

    AppearanceTest test;
    QScrollArea* preview = nullptr;

private:
    const QFont m_before;
};

} // namespace

TEST_CASE("Match far below in a low preview")
{
    LowPreview low([](HistoryStore& store) {
        REQUIRE(store.add(textCopy("needle\n" + QString("line\n").repeated(300))));
        REQUIRE(store.add(fileCopy({{"file:///home/needle/" + QByteArray("a very long name ").repeated(8).toPercentEncoding() + ".txt", false, 1'000, 1'000}})));
        QList<FileDetails> files;
        for (int i = 0; i < 40; ++i)
            files << FileDetails{"file:///home/u/" + QByteArray(i == 30 ? "needle" : "other") + QByteArray::number(i) + ".txt", false, 1'000, 1'000};
        REQUIRE(store.add(fileCopy(files)));
        REQUIRE(store.add(textCopy(QString("line\n").repeated(300) + "needle\n" + QString("line\n").repeated(50))));
    });
    low.test.searchFor("needle");
    REQUIRE(low.test.list().rowCount() == 4);
    const auto* text = low.test.child<QTextEdit>("previewText");
    const auto isMatchShown = [&] {
        REQUIRE(text->extraSelections().size() == 1);
        return low.shows(text->viewport(), text->cursorRect(text->extraSelections().first().cursor));
    };
    low.choose(0);
    REQUIRE(barsIn(low.preview) == QStringList{"previewScroll"});
    CHECK(isMatchShown());
    CHECK(low.scrolled() > 0);
    low.choose(1);
    const auto* files = low.test.child<FileList>("fileList");
    REQUIRE(files->currentIndex().row() == 30);
    CHECK(low.shows(files->viewport(), files->visualRect(files->currentIndex())));
    low.choose(2);
    const QWidget* folder = low.test.child("fileFolder");
    CHECK(low.shows(folder, folder->rect()));
    low.choose(3); // what is in view at the top needs no scrolling
    CHECK(isMatchShown());
    const bool hasScrolled = low.scrolled() > 0;
    low.preview->verticalScrollBar()->setValue(0);
    CHECK(isMatchShown() != hasScrolled);
    // Another word in the same entry, and a window that gets low only now.
    low.choose(0);
    low.test.searchFor("");
    low.choose(0);
    low.resize({1'150, 900});
    low.preview->verticalScrollBar()->setValue(0);
    low.test.searchFor("needle");
    low.settle();
    CHECK(isMatchShown());
}

TEST_CASE("Match stays in view when something above it grows later")
{
    LowPreview low([](HistoryStore& store) {
        REQUIRE(store.add(fileCopy({{"file:///home/needle/" + QByteArray("a very long name ").repeated(8).toPercentEncoding() + ".txt", false, 1'000, 1'000}})));
    });
    low.test.searchFor("needle");
    low.choose(0);
    const QWidget* folder = low.test.child("fileFolder");
    REQUIRE(low.shows(folder, folder->rect()));
    // As when the state of the file is known only after a while.
    auto* state = low.test.child<QLabel>("fileState");
    const int before = folder->mapTo(low.preview->widget(), QPoint()).y();
    const auto grow = [&](int lines) {
        state->setText(QString("line\n").repeated(lines));
        QTest::qWait(50);
    };
    grow(4);
    REQUIRE(folder->mapTo(low.preview->widget(), QPoint()).y() > before + low.preview->viewport()->height() / 2);
    CHECK(low.shows(folder, folder->rect()));

    // Whoever has scrolled stays there.
    low.preview->verticalScrollBar()->triggerAction(QAbstractSlider::SliderToMinimum);
    grow(6);
    CHECK(low.scrolled() == 0);
}

TEST_CASE("Low preview fits its contents after each entry")
{
    // The same length, minute and kind, so nothing but the text itself changes.
    LowPreview low([](HistoryStore& store) {
        REQUIRE(store.add(textCopy(QString("a\n").repeated(200))));
        REQUIRE(store.add(textCopy(QString("a ").repeated(200))));
    });
    const auto* text = low.test.child<QTextEdit>("previewText");
    for (const int row : {0, 1, 0}) {
        INFO("row " << row);
        low.choose(row);
        const int needed = int(std::ceil(text->document()->size().height()));
        CHECK(text->viewport()->height() >= needed);
        CHECK((text->viewport()->height() <= needed + 2 || low.preview->verticalScrollBar()->maximum() == 0));
    }
}

TEST_CASE("Picture that cannot be shown in a low window")
{
    LowPreview low([](HistoryStore& store) { fillWithEachKind(store); });
    low.choose(2);
    const auto* picture = low.test.child("picture");
    const auto* symbol = low.test.child("pictureSymbol");
    const auto* note = low.test.child("pictureNote");
    REQUIRE(eventually([&] { return symbol->isVisible() && note->isVisible(); }));
    for (int height = 750; height >= 400; height -= 10) {
        INFO("height " << height);
        low.resize({900, height});
        CHECK_FALSE(symbol->geometry().intersects(note->geometry()));
        CHECK(note->height() >= note->heightForWidth(note->width()));
        CHECK(symbol->height() >= symbol->sizeHint().height());
        CHECK(picture->rect().contains(symbol->geometry().united(note->geometry())));
    }
}

TEST_CASE("Focus ring stays with its control in a low preview")
{
    LowPreview low([](HistoryStore& store) { REQUIRE(store.add(textCopy(QString("line\n").repeated(300)))); });
    low.choose(0);
    for (int i = 0; i < 40 && focused() != u"pin"; ++i)
        low.test.press(Qt::Key_Tab);
    REQUIRE(focused() == u"pin");
    const auto* ring = low.test.window->findChild<FocusRing*>();
    REQUIRE(ring);
    CHECK(eventually([&] { return ring->isVisible(); }));
    const QWidget* pin = low.test.child("pin");
    const auto shown = [&] { return ring->mask().isEmpty() ? QRegion(ring->geometry()) : ring->mask().translated(ring->pos()); };
    // Half of the button, then all of it, goes under the upper edge.
    const int top = low.preview->mapTo(low.test.window.get(), QPoint()).y();
    low.preview->verticalScrollBar()->setValue(pin->mapTo(low.preview->widget(), QPoint()).y() + pin->height() / 2);
    QTest::qWait(50);
    CHECK(ring->isVisible());
    CHECK(shown().boundingRect().top() >= top - 3);
    low.preview->verticalScrollBar()->setValue(300);
    CHECK(eventually([&] { return !ring->isVisible(); }));
    low.preview->verticalScrollBar()->setValue(0);
    CHECK(eventually([&] { return ring->isVisible() && shown().boundingRect() == ring->geometry(); }));
}

// What Clip says about the keys and the extension, in the smallest window that a screen of 1920 x 1080 at 200 percent leaves.
TEST_CASE("Words about GNOME fit in every size")
{
    const Language language = GENERATE(Language::Russian, Language::English);
    const TextSize textSize = GENERATE(TextSize::Small, TextSize::Normal, TextSize::Large);
    INFO("language " << int(language) << ", text size " << int(textSize));
    const QFont before = QApplication::font();
    const auto restore = qScopeGuard([&] { QApplication::setFont(before); });
    QFont font = before;
    font.setPixelSize(15);
    QApplication::setFont(font);
    AppearanceTest test;
    test.settings.olderMs = 50;
    test.isGnome = true;
    test.isPlasmaWayland = false;
    test.language = language;
    test.scheme.choose({.textSize = textSize});
    prepare(test.file, [](HistoryStore& store) { fillWithEachKind(store); });
    test.open();
    const auto shrink = [&](QWidget* window, double width, double height) {
        const QSize smallest = leastWindowSize(test.scheme.look(), width, height, QSize(900, 490));
        window->setMinimumSize(smallest);
        window->resize(smallest);
        REQUIRE(eventually([&] { return window->size() == smallest; }));
        QTest::qWait(50);
    };
    shrink(test.window.get(), 800, 500);
    auto* notices = test.window->findChild<Notices*>();
    const Wording& wording = *test.wording;
    const auto fits = [&](Notices::Kind kind, const Notices::Words& words, const Notices::Action& action = {}) {
        INFO(words().toStdString());
        notices->show(kind, words, action);
        if (!eventually([&] { return notices->isShown(kind) && cutOffInMain(*test.window).isEmpty(); }, 1'000))
            CHECK(cutOffInMain(*test.window) == QStringList());
        if (action.label && textSize == TextSize::Large)
            test.window->grab().save(language == Language::Russian ? "gnome-words.png" : "gnome-words-english.png");
        notices->hide(kind);
    };
    for (const Outcome outcome : {Outcome::NotSent, Outcome::KeyTaken, Outcome::ClipboardLost, Outcome::NotTaken, Outcome::Unsure, Outcome::MaybeElsewhere}) {
        for (const EntryType type : {EntryType::Text, EntryType::Files})
            fits(Notices::Kind::Copied, [&] { return pasteWords(outcome, type, PasteKeys::CtrlShiftInsert, wording); });
    }
    fits(Notices::Kind::Extension, [&] { return wording(text::extensionOff); }, {&text::turnOnExtension, {}, [] {}});
    fits(Notices::Kind::HotkeysReady, [&] { return readyText(test.hotkeys, wording); });
    test.connectRecorder();
    test.recording->setDesktopConnected(false);
    REQUIRE(eventually([&] { return test.child("extensionOlder")->isVisible(); }));
    QTest::qWait(30);
    // The new height of a line can take longer: 235 ms have been measured on a busy computer.
    (void)eventually([&] { return cutOffInMain(*test.window).isEmpty(); }, 1'000);
    CHECK(cutOffInMain(*test.window) == QStringList());
    CHECK(test.label("extensionOlder") == wording(text::extensionOlder));

    // The page "Общие" with what it says about the hotkeys there.
    test.hotkeys.present = Hotkeys::Kind::Gnome;
    test.openSettings(SettingsPage::General);
    shrink(test.page.get(), 760, 480);
    const auto pageFits = [&](const HotkeyState& state) {
        test.hotkeys.set(state, state);
        QTest::qWait(30);
        INFO(test.said("hotkeysFact").toStdString());
        const auto* area = test.part<QScrollArea>("page");
        (void)eventually([&] { return cutOff(*area->widget()).isEmpty(); }, 1'000);
        CHECK(cutOff(*area->widget()) == QStringList());
        CHECK(area->widget()->width() <= area->viewport()->width());
    };
    pageFits({}); // after the next login
    pageFits({.works = {}, .isTaken = true, .owner = "Other"});
    test.recording->setDesktopConnected(true);
    pageFits({});
    pageFits({.works = defaultHotkey(Function::Quick), .isTaken = false, .owner = {}});

    // Said in the other language at once.
    const Language other = language == Language::Russian ? Language::English : Language::Russian;
    test.recording->setDesktopConnected(false);
    REQUIRE(eventually([&] { return test.child("extensionOlder")->isVisible(); }));
    test.wording->setLanguage(other);
    CHECK(test.label("extensionOlder") == Wording(other)(text::extensionOlder));
}
