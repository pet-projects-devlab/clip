#include "program.hpp"
#include "settings_fixture.hpp"

#include <catch2/generators/catch_generators.hpp>

#include <QLayout>
#include <QListWidget>
#include <QScrollArea>
#include <QScopeGuard>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

const Program notes{"org.example.notes", "Notes"}, mail{"org.example.mail", "Mail"}, onePassword{"1password", "1Password"};

NewEntry from(const Program& program, const QString& text)
{
    NewEntry copy = textCopy(text, QDateTime::currentMSecsSinceEpoch());
    copy.program = program;
    return copy;
}

// The page beside the main window, with installed programs of its own.
class PrivacyTest : public SettingsTest {
public:
    PrivacyTest()
    {
        outside.readPrograms = [path = m_programs.path()] { return recorder::DesktopEntries::read({path}, {"en"}); };
    }
    void install(const QString& id, const QString& name) const
    {
        QFile file(m_programs.filePath(id + ".desktop"));
        REQUIRE(file.open(QIODevice::WriteOnly));
        file.write("[Desktop Entry]\nType=Application\nName=" + name.toUtf8() + "\n");
    }
    void openPage()
    {
        open();
        openSettings(SettingsPage::Privacy);
        REQUIRE(eventually([&] { return window->icons().entries() != nullptr; }));
        QTest::qWait(50); // the numbers
    }
    // What the rows of the list say, from top to bottom.
    QStringList rows() const
    {
        QStringList result;
        for (const QLabel* title : page->findChildren<QLabel*>("program")) {
            QString row = title->text();
            for (const char* name : {"entries", "origin"}) {
                const auto* more = title->parentWidget()->findChild<QLabel*>(QString::fromLatin1(name));
                row += more ? " | " + more->text() : QString();
            }
            result << row;
        }
        return result;
    }
    QPushButton* button(const char* what, const QString& id) const
    {
        return page->findChild<QPushButton*>(QString::fromLatin1(what) + id);
    }
    void press(const char* what, const QString& id) const
    {
        REQUIRE(button(what, id));
        button(what, id)->click();
    }
    using SettingsTest::press;
    bool isExcluded(const QString& id) const { return app::isExcluded(values->exclusions(), id); }

    // The dialog in which a program is chosen, as soon as it has its list.
    QDialog* programDialog() const
    {
        REQUIRE(eventually([&] { return dialog() && dialog()->objectName() == u"programDialog"; }));
        REQUIRE(eventually([&] { return !offered().isEmpty(); }));
        return dialog();
    }
    QListWidget* list() const { return dialog()->findChild<QListWidget*>("programs"); }
    QStringList offered() const
    {
        QStringList result;
        for (int i = 0; i < list()->count(); ++i)
            result << list()->item(i)->text();
        return result;
    }
    void find(const QString& words) const
    {
        auto* field = programDialog()->findChild<QLineEdit*>("programSearch");
        field->clear();
        typeInto(field, words);
    }
    // Chooses the first program that is found.
    void add(const QString& words)
    {
        part<QPushButton>("addProgram")->click();
        find(words);
        answer("choose");
    }

private:
    const QTemporaryDir m_programs;
};

const QString nameless = QStringLiteral("Clip не видит, из какой программы скопировано. Исключённые программы сейчас записываются, кроме помеченных паролей. "
                                         "Выйдите из системы и войдите снова.");
const QString otherQtWords = QStringLiteral("Исключения программ сейчас не действуют: установите новый пакет Clip.");

// With a recorder, which this test plays, and a short time until names count as missing.
class NamingTest : public PrivacyTest {
public:
    NamingTest() { settings.namesMissingMs = 300; }
    void openAll()
    {
        open();
        connectRecorder();
        openSettings(SettingsPage::Privacy);
    }
    void say(bool isNaming) { recorder->send(handover::Naming{isNaming}); }
    // What page and main window say, after enough time.
    QStringList told()
    {
        QTest::qWait(500);
        QStringList result{said("nameless")};
        for (const char* name : {"programsNameless", "otherQt"}) {
            if (const auto* notice = window->findChild<QLabel*>(QString::fromLatin1(name)); notice && notice->isVisible())
                result << notice->text();
        }
        return result;
    }
};

// A session on this desktop, while this object is there.
class OnDesktop {
public:
    explicit OnDesktop(const QByteArray& name) { qputenv("XDG_CURRENT_DESKTOP", name); }
    ~OnDesktop() { m_before.isEmpty() ? qunsetenv("XDG_CURRENT_DESKTOP") : qputenv("XDG_CURRENT_DESKTOP", m_before); }

private:
    const QByteArray m_before = qgetenv("XDG_CURRENT_DESKTOP");
};

} // namespace

TEST_CASE("Known managers are excluded from the start")
{
    PrivacyTest test;
    test.install("org.keepassxc.KeePassXC", "KeePassXC");
    test.install("com.bitwarden.desktop", "Bitwarden");
    test.install("org.example.notes", "Notes");
    prepare(test.file, [](HistoryStore& store) { REQUIRE(store.add(from(onePassword, "a"))); });
    test.openPage();
    CHECK(eventually([&] {
        return test.rows() == QStringList{"KeePassXC | добавлено автоматически", "Bitwarden | добавлено автоматически",
                                          "1Password | Записей в истории: 1 | добавлено автоматически"};
    }));
    CHECK(test.said("otherManagers") == u"Также исключены, если появятся: KeePass, Enpass, Proton Pass, GNOME Secrets.");
}

TEST_CASE("Rules follow the settings")
{
    const HistoryFile file;
    const QTemporaryDir runtime, config;
    const QByteArray before = qgetenv("XDG_RUNTIME_DIR");
    const auto restore = qScopeGuard([&] { qputenv("XDG_RUNTIME_DIR", before); });
    qputenv("XDG_RUNTIME_DIR", runtime.path().toUtf8());
    Recording::Settings settings;
    settings.recorder = "/nonexistent";
    settings.adoptMs = 60'000;
    ClipApp clip(file.path(), Language::Russian, settings, config.filePath("clip.conf"));
    REQUIRE(clip.start(ClipApp::Show::Nothing) == ClipApp::Start::Running);

    // This test in the part of the recorder.
    auto* socket = new QLocalSocket;
    socket->connectToServer(handover::socketPath());
    REQUIRE(socket->waitForConnected());
    handover::Connection recorder(socket);
    QList<handover::Rules> rules;
    QObject::connect(&recorder, &handover::Connection::received, &recorder, [&](const handover::Message& message) {
        if (const auto* its = std::get_if<handover::Rules>(&message))
            rules << *its;
    });
    recorder.send(handover::Hello{handover::protocolVersion, 4'000'000});
    REQUIRE(eventually([&] { return !rules.isEmpty(); }));
    QStringList known;
    for (const Exclusion& manager : knownManagers())
        known << manager.ids;
    CHECK(rules.size() == 1); // not first others
    CHECK(rules.last().excluded == known);
    CHECK(rules.last().maxBytes == 64 * 1024 * 1024);

    Settings& values = clip.retention().settings();
    values.exclude({.name = "Notes", .ids = {"org.example.notes", "notes_notes"}});
    CHECK(eventually([&] { return rules.last().excluded == known + QStringList{"org.example.notes", "notes_notes"}; }));
    values.setMaxCopyBytes(5 * 1024 * 1024);
    CHECK(eventually([&] { return rules.last().maxBytes == 5 * 1024 * 1024; }));
    values.include(knownManagers().first());
    CHECK(eventually([&] { return !rules.last().excluded.contains("keepassxc"); }));
}

TEST_CASE("Program is removed from the list and put back")
{
    PrivacyTest test;
    test.install("org.keepassxc.KeePassXC", "KeePassXC");
    test.install("enpass", "Enpass");
    test.open();
    test.values->exclude({.name = "Notes", .ids = {"org.example.notes"}});
    test.openSettings(SettingsPage::Privacy);
    const QStringList before{"KeePassXC | добавлено автоматически", "Enpass | добавлено автоматически", "Notes | добавлено вами"};
    REQUIRE(eventually([&] { return test.rows() == before; }));

    test.button("remove:", "enpass")->setFocus();
    test.press("remove:", "enpass");
    const QStringList removed{"KeePassXC | добавлено автоматически", "Enpass снова записывается", "Notes | добавлено вами"};
    CHECK(test.rows() == removed);
    CHECK_FALSE(test.isExcluded("enpass"));
    CHECK(QApplication::focusWidget() == test.button("putBack:", "enpass"));
    test.press("remove:", "org.keepassxc.keepassxc");
    CHECK(test.rows() == QStringList{"KeePassXC снова записывается", "Enpass снова записывается", "Notes | добавлено вами"});
    test.press("putBack:", "org.keepassxc.keepassxc");
    CHECK(test.rows() == removed);
    CHECK(test.isExcluded("keepassxc"));

    test.page->build();
    CHECK(test.rows() == removed);
    test.page->showPage(SettingsPage::History);
    CHECK(test.rows().isEmpty());
    test.page->showPage(SettingsPage::Privacy);
    CHECK(test.rows() == removed);

    SECTION("put back later")
    {
        test.press("putBack:", "enpass");
        CHECK(test.rows() == before);
        CHECK(test.isExcluded("ENPASS"));
    }
    SECTION("the window was closed")
    {
        test.page->close();
        test.page->showPage(SettingsPage::History);
        test.page->showPage(SettingsPage::Privacy);
        CHECK(test.rows() == QStringList{"KeePassXC | добавлено автоматически", "Notes | добавлено вами"});
        CHECK(Settings(test.settingsPath()).exclusions() == test.values->exclusions());
    }
    SECTION("cannot be saved")
    {
        REQUIRE(test.said("notSaved").isEmpty());
        QFile::remove(test.settingsPath());
        REQUIRE(QDir().mkpath(test.settingsPath() + "/in the way"));
        test.press("putBack:", "enpass");
        CHECK_FALSE(test.said("notSaved").isEmpty());
        CHECK(test.isExcluded("enpass"));
    }
}

TEST_CASE("Page says what exclusions cannot do")
{
    const bool isKde = GENERATE(true, false);
    const OnDesktop desktop(isKde ? "KDE" : "ubuntu:GNOME");
    PrivacyTest test;
    test.openPage();
    QStringList said;
    for (const QLabel* label : test.page->findChildren<QLabel*>()) {
        if (label->isVisible())
            said << label->text();
    }
    for (const char16_t* sentence : {
             u"Пароли, которые менеджер паролей пометил как секретные, не записываются никогда.",
             u"Clip смотрит, окно какой программы было активно при копировании. Копия из открытого окна исключённой программы не записывается.",
             u"Clip может не узнать программу, если она копирует в фоне, без своего окна. Расширение менеджера паролей в браузере для Clip не "
             u"отличается от самого браузера. Если нужна уверенность, приостановите запись.",
         })
        CHECK(said.contains(QString::fromUtf16(sentence)));

    const auto limits = [&] {
        QStringList shown;
        for (const QLabel* label : test.page->findChildren<QLabel*>("limit")) {
            if (label->isVisible())
                shown << label->text();
        }
        return shown;
    };
    CHECK(limits().isEmpty());
    test.part<QPushButton>("moreLimits")->click();
    CHECK(limits().contains("То, что лежало в буфере обмена до запуска Clip, записывается: из какой оно программы, узнать нельзя."));
    CHECK(limits().size() == (isKde ? 7 : 5));
    CHECK(limits().filter("Plasma").size() == (isKde ? 1 : 0));
    CHECK(limits().filter("X11").size() == (isKde ? 1 : 0));
    test.page->build();
    CHECK(limits().size() == (isKde ? 7 : 5));
    test.part<QPushButton>("moreLimits")->click();
    CHECK(limits().isEmpty());
}

TEST_CASE("Pause on the page")
{
    PrivacyTest test;
    test.open();
    test.connectRecorder();
    test.openSettings(SettingsPage::Privacy);
    const auto isResumable = [&] { return test.part("resume")->isVisible(); };
    CHECK(test.said("pauseState") == u"Запись включена");
    CHECK_FALSE(isResumable());
    test.part<QPushButton>("pause5Minutes")->click();
    CHECK(test.recording->isPaused());
    CHECK(test.said("pauseState") == test.label("recordingState"));
    CHECK(test.said("pauseState").contains("до " + QLocale(QLocale::Russian).toString(test.recording->pausedUntil().value().time(), "HH:mm")));
    CHECK(isResumable());
    test.part<QPushButton>("pauseOpen")->click();
    CHECK(test.recording->isPaused());
    CHECK_FALSE(test.recording->pausedUntil());
    test.part("resume")->setFocus();
    test.part<QPushButton>("resume")->click();
    CHECK_FALSE(test.recording->isPaused());
    CHECK_FALSE(isResumable());
    CHECK(QApplication::focusWidget() == test.part("pause5Minutes"));
}

TEST_CASE("Largest copy is chosen")
{
    SettingsTest test;
    test.open();
    test.openSettings();
    CHECK(test.part<QPushButton>("maxCopy")->text() == u"64 МБ");
    test.choose("maxCopy", "5 МБ");
    CHECK(test.values->maxCopyBytes() == 5 * 1024 * 1024);
    CHECK(test.part<QPushButton>("maxCopy")->text() == u"5 МБ");
}

TEST_CASE("Program is chosen from the list")
{
    PrivacyTest test;
    test.install("org.example.writer", "Writer");
    test.install("org.example.mail", "Mail");
    test.install("org.clip.Clip", "Clip");
    test.install("rtl", "\u0645\u062d\u0631\u0631 & Co");
    prepare(test.file, [](HistoryStore& store) { REQUIRE(store.add(from(mail, "a"))); });
    test.openPage();
    test.part<QPushButton>("addProgram")->click();
    test.programDialog();
    REQUIRE(eventually([&] { return test.offered().size() == 5; }));
    CHECK(test.offered().first(4) == QStringList{"Есть в истории", "Mail", "Установленные", "Writer"});
    CHECK(eventually([] { return QApplication::focusWidget() && QApplication::focusWidget()->objectName() == u"programSearch"; }));
    test.find("ma");
    CHECK(test.offered() == QStringList{"Есть в истории", "Mail"});
    test.answer("choose");
    CHECK(test.question().contains("«Mail»: 1."));
    test.answer("cancel");
    CHECK(test.rows() == QStringList{"Mail | Записей в истории: 1 | добавлено вами"});

    test.add("RITE");
    CHECK(eventually([&] { return test.rows().contains("Writer | добавлено вами"); }));
    test.add("& co");
    CHECK(eventually([&] { return test.rows().size() == 3; }));
    CHECK(test.rows().last() == u"\u0645\u062d\u0631\u0631 & Co | добавлено вами");
    CHECK(test.button("remove:", "rtl")->accessibleName() == u"Убрать из списка: \u2068\u0645\u062d\u0631\u0631 & Co\u2069");
    CHECK_FALSE(test.dialog()); // nothing to ask about

    // All are on the list now.
    test.part<QPushButton>("addProgram")->click();
    REQUIRE(eventually([&] { return test.dialog() && test.dialog()->findChild<QLabel*>("nothingFound")->isVisible(); }));
    CHECK(test.offered().isEmpty());
    test.answer("cancel");
    const Settings again(test.settingsPath()); // as after a restart
    for (const char* id : {"org.example.mail", "org.example.writer", "rtl"})
        CHECK(app::isExcluded(again.exclusions(), QString::fromLatin1(id)));
}

TEST_CASE("Program that is not on offer")
{
    PrivacyTest test;
    test.install("org.example.writer", "Writer");
    test.openPage();
    test.part<QPushButton>("addProgram")->click();
    test.find("nobody");
    const auto* words = test.dialog()->findChild<QLabel*>("nothingFound");
    CHECK(words->isVisible());
    CHECK(words->text() == u"Программа не найдена. Скопируйте что-нибудь в этой программе, и она появится здесь.");
    CHECK_FALSE(test.dialog()->findChild<QPushButton*>("choose")->isEnabled());
    test.press(Qt::Key_Return);
    CHECK(test.dialog());
    typeInto(QApplication::focusWidget(), "x");
    test.dialog()->findChild<QLineEdit*>("programSearch")->clear();
    CHECK_FALSE(words->isVisible());
    CHECK(test.dialog()->findChild<QPushButton*>("choose")->isEnabled());
    test.answer("cancel");
    CHECK(test.values->exclusions() == knownManagers());
}

TEST_CASE("Entries of an excluded program are deleted")
{
    PrivacyTest test;
    prepare(test.file, [](HistoryStore& store) {
        for (int i = 0; i < 5; ++i) {
            const qint64 id = valueOf(store.add(from(notes, QString("note %1").arg(i))));
            if (i < 2)
                REQUIRE(store.setPinned(id, true));
        }
        REQUIRE(store.add(from(mail, "letter")));
        REQUIRE(store.add(textCopy("unknown", QDateTime::currentMSecsSinceEpoch())));
    });
    test.open();
    test.connectRecorder();
    test.openSettings(SettingsPage::Privacy);
    test.service->failNext(StoreError::DiskFull);
    test.copy(from(notes, "waiting"));
    REQUIRE(eventually([&] { return test.recording->waitingCopies() == 1; }));
    test.add("notes");
    CHECK(test.question() == u"В истории есть записи из программы «Notes»: 3. Удалить их? Вернуть их нельзя. Записи, у которых программа неизвестна, так не найти.");
    CHECK(test.dialog()->findChild<QLabel*>("pinned")->text() == u"Закреплённые останутся: 2.");
    test.answer("delete");
    CHECK(eventually([&] { return test.stored() == QStringList{"letter", "note 0", "note 1", "unknown"}; }));
    QTest::qWait(500);
    CHECK(test.stored() == QStringList{"letter", "note 0", "note 1", "unknown"});
    CHECK(test.recording->waitingCopies() == 0);
    CHECK(eventually([&] { return test.rows() == QStringList{"Notes | Записей в истории: 2 | добавлено вами"}; }));
    CHECK_FALSE(test.button("delete:", notes.id)); // the pinned ones stay
    CHECK_FALSE(test.child("undoOffer")->isVisible());
}

TEST_CASE("Entries of an excluded program cannot be deleted")
{
    PrivacyTest test;
    prepare(test.file, [](HistoryStore& store) { REQUIRE(store.add(from(notes, "note"))); });
    test.openPage();
    CHECK(test.said("entriesFailed").isEmpty());
    SECTION("the history cannot be read")
    {
        test.part<QPushButton>("addProgram")->click();
        test.find("notes");
        test.service->failNext(StoreError::Busy);
        test.answer("choose");
        CHECK(eventually([&] { return test.said("entriesFailed") == u"Не удалось прочитать историю: история занята другой программой."; }));
        CHECK(test.isExcluded(notes.id));
        CHECK_FALSE(test.dialog());
    }
    SECTION("the disk is full")
    {
        test.add("notes");
        test.question();
        test.service->failNext(StoreError::DiskFull);
        test.answer("delete");
        CHECK(eventually([&] { return test.said("entriesFailed") == u"Удалить удалось не всё: на диске нет места. Попробуйте ещё раз."; }));
        CHECK(test.stored() == QStringList{"note"});
        // The next attempt takes the sentence away.
        test.press("delete:", notes.id);
        test.question();
        test.answer("delete");
        CHECK(eventually([&] { return test.stored().isEmpty(); }));
        CHECK(eventually([&] { return test.said("entriesFailed").isEmpty(); }));
    }
}

TEST_CASE("Entries are kept at first")
{
    PrivacyTest test;
    prepare(test.file, [](HistoryStore& store) {
        REQUIRE(store.setPinned(valueOf(store.add(from(notes, "pinned"))), true));
        REQUIRE(store.add(from({"ORG.example.Notes", "Notes"}, "a")));
        REQUIRE(store.add(from(notes, "b")));
        REQUIRE(store.add(from(mail, "letter")));
    });
    test.openPage();
    test.add("notes");
    test.question();
    test.answer("cancel");
    CHECK(test.isExcluded(notes.id));
    CHECK(test.stored() == QStringList{"a", "b", "letter", "pinned"});
    CHECK(eventually([&] { return test.rows() == QStringList{"Notes | Записей в истории: 3 | добавлено вами"}; }));
    test.press("delete:", test.values->exclusions().last().ids.first());
    CHECK(test.question().contains("«Notes»: 2."));
    test.answer("delete");
    CHECK(eventually([&] { return test.stored() == QStringList{"letter", "pinned"}; }));
}

TEST_CASE("Programs without a history")
{
    PrivacyTest test;
    test.install("org.example.writer", "Writer");
    REQUIRE(QDir().mkpath(test.file.path())); // so it cannot be opened
    test.create();
    test.openSettings(SettingsPage::Privacy);
    test.add("writer");
    CHECK(eventually([&] { return test.rows() == QStringList{"Writer | добавлено вами"}; }));
    CHECK_FALSE(test.dialog());
}

TEST_CASE("Programs cannot be named")
{
    CHECK(Recording::Settings().namesMissingMs == 10'000);
    const QTemporaryDir folder;
    const QString kept = folder.filePath("clip.conf");
    {
        NamingTest test;
        test.openAll();
        CHECK(test.told() == QStringList{""});
        test.say(false);
        CHECK(test.told() == QStringList{nameless, nameless});
        test.click("programsNamelessDismiss");
        CHECK(test.told() == QStringList{nameless});
        REQUIRE(QFile::copy(test.settingsPath(), kept));
    }
    NamingTest test; // Clip is started again
    REQUIRE(QFile::copy(kept, test.settingsPath()));
    test.openAll();
    test.say(false);
    CHECK(test.told() == QStringList{nameless});
    test.page->build();
    CHECK(test.said("nameless") == nameless);
    test.say(true);
    CHECK(test.told() == QStringList{""});
    test.say(false);
    CHECK(test.told() == QStringList{nameless, nameless});
    test.recorder.reset(); // no recorder: nothing is known
    CHECK(test.told() == QStringList{""});
}

TEST_CASE("Clip does not fit the installed Qt")
{
    NamingTest test;
    test.openAll();
    test.recorder->send(handover::State{handover::RecorderState::Recording, "other-qt"});
    test.say(false);
    const QStringList told = test.told();
    REQUIRE(told.size() == 2); // one message in the main window
    CHECK(told.first() == otherQtWords);
    CHECK(told.last().endsWith(otherQtWords));
    for (const Exclusion& manager : knownManagers())
        test.values->include(manager);
    CHECK_FALSE(test.told().value(1).contains(otherQtWords)); // nothing is excluded
}

TEST_CASE("No message without a reason")
{
    NamingTest test;
    test.openAll();
    SECTION("for a short time")
    {
        for (int i = 0; i < 4; ++i) {
            test.say(false);
            QTest::qWait(150);
            test.say(true);
        }
        CHECK(test.told() == QStringList{""});
    }
    SECTION("nothing is excluded")
    {
        for (const Exclusion& manager : knownManagers())
            test.values->include(manager);
        test.say(false);
        CHECK(test.told() == QStringList{nameless}); // the page only
        test.values->exclude(knownManagers().first());
        CHECK(test.told() == QStringList{nameless, nameless});
    }
    SECTION("during a pause")
    {
        test.recording->setPaused(true);
        test.say(false);
        CHECK(test.told() == QStringList{nameless});
        test.recording->setPaused(false);
        CHECK(test.told() == QStringList{nameless, nameless});
    }
}

TEST_CASE("List after a damaged settings file")
{
    const HistoryFile file;
    const QTemporaryDir folder;
    const QString path = folder.filePath("clip.conf");
    {
        QFile conf(path);
        REQUIRE(conf.open(QIODevice::WriteOnly));
        conf.write("this is no settings file\nat all\n");
    }
    Recording::Settings settings;
    settings.recorder = "/nonexistent";
    ClipApp clip(file.path(), Language::Russian, settings, path);
    REQUIRE(clip.start() == ClipApp::Start::Running);
    REQUIRE(eventually([&] { return clip.window().isUpToDate(); }));
    CHECK(clip.retention().settings().exclusions() == knownManagers());
    const QStringList kept = QDir(folder.path()).entryList({"clip.conf.damaged-*"});
    REQUIRE(kept.size() == 1);
    const auto* notice = clip.window().findChild<QLabel*>("settingsSetAside");
    CHECK(notice->isVisible());
    CHECK(notice->text().contains(kept.first()));
    CHECK(notice->text().endsWith("Ваш список исключённых программ потерян, добавьте программы ещё раз."));
    clip.window().findChild<QPushButton*>("settingsSetAsideButton")->click();
    REQUIRE(eventually([&] { return clip.settingsWindow() && clip.settingsWindow()->isVisible(); }));
    CHECK(clip.settingsWindow()->findChild<QPushButton*>("addProgram"));
}

TEST_CASE("Privacy page in both languages and themes")
{
    const QFont before = QApplication::font();
    const auto restore = qScopeGuard([&] { QApplication::setFont(before); });
    QFont font = before;
    font.setPixelSize(GENERATE(15, 30));
    QApplication::setFont(font);
    const OnDesktop desktop("KDE"); // with all limits
    NamingTest test;
    test.language = GENERATE(Language::Russian, Language::English);
    const bool isDark = GENERATE(false, true);
    test.scheme.set(isDark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
    test.install("org.keepassxc.KeePassXC", "KeePassXC");
    test.install("enpass", "Enpass");
    test.install("org.example.one", "Terminal");
    test.install("org.example.two", "Terminal");
    prepare(test.file, [](HistoryStore& store) {
        REQUIRE(store.setPinned(valueOf(store.add(from(notes, "a"))), true));
        REQUIRE(store.add(from(notes, "b")));
        REQUIRE(store.add(from(mail, "c")));
    });
    test.openAll();
    test.page->resize(test.scheme.look().px(760), test.scheme.look().px(480)); // on a screen that has room for it
    test.values->exclude({.name = "Notes", .ids = {notes.id}});
    REQUIRE(eventually([&] { return test.button("delete:", notes.id) != nullptr; }));
    test.press("remove:", "enpass");
    test.part<QPushButton>("moreLimits")->click();
    test.say(false);
    CHECK(test.told().size() == 2);

    const auto save = [&](QWidget* widget, const char* name) { // for people to look at
        if (const QString folder = qEnvironmentVariable("CLIP_TEST_PICTURES"); !folder.isEmpty() && font.pixelSize() == 15)
            CHECK(widget->grab().save(folder + '/' + name + (isDark ? "-dark" : "-light") + (test.language == Language::English ? "-english.png" : ".png")));
    };
    checkLook(test.page.get());
    const auto* page = test.page->findChild<QScrollArea*>("page");
    save(test.window.get(), "programs-nameless");
    test.recording->pauseFor(std::chrono::hours(1));
    QTest::qWait(50);
    checkLook(test.page.get());
    save(page->widget(), "privacy-page");
    CHECK(page->widget()->width() <= page->viewport()->width()); // it only scrolls down
    CHECK(page->viewport()->grab().toImage().pixelColor(5, 5) == coloursOf(isDark).win);
    test.part<QPushButton>("addProgram")->click();
    test.programDialog();
    REQUIRE(eventually([&] { return test.offered().contains("Terminal"); }));
    QTest::qWait(50);
    checkLook(test.dialog());
    save(test.dialog(), "program-dialog");
    CHECK(test.list()->grab().toImage().pixelColor(5, test.list()->height() - 5) == coloursOf(isDark).field);
    test.find("nobody");
    QTest::qWait(50);
    checkLook(test.dialog());
    test.answer("cancel");
    test.press("delete:", notes.id);
    test.question();
    CHECK(eventually([&] { return test.dialog()->height() >= test.dialog()->layout()->totalHeightForWidth(test.dialog()->width()); }));
    QTest::qWait(50);
    checkLook(test.dialog());
    save(test.dialog(), "entries-question");
    test.answer("cancel");
}

TEST_CASE("Privacy page with the keyboard alone")
{
    PrivacyTest test;
    test.install("org.keepassxc.KeePassXC", "KeePassXC");
    prepare(test.file, [](HistoryStore& store) { REQUIRE(store.add(from(notes, "a"))); });
    test.open();
    test.connectRecorder();
    test.openSettings();
    const auto focused = [] { return QApplication::focusWidget() ? QApplication::focusWidget()->objectName() : QString(); };
    const auto goTo = [&](const QString& name) {
        for (int i = 0; i < 30 && focused() != name; ++i)
            test.press(Qt::Key_Tab);
        REQUIRE(focused() == name);
    };
    goTo("privacyItem");
    test.press(Qt::Key_Space);
    REQUIRE(eventually([&] { return test.rows().size() == 1; }));
    QTest::qWait(100);
    CHECK(focused() == u"privacyItem");

    // Once around in the order seen.
    const auto around = [&] {
        QStringList order;
        for (int i = 0; i < 30 && !order.contains(focused()); ++i) {
            const QWidget* widget = QApplication::focusWidget();
            order << focused();
            INFO(focused().toStdString());
            CHECK_FALSE((widget->accessibleName().isEmpty() && qobject_cast<const QPushButton*>(widget)->text().isEmpty()));
            const auto* ring = test.page->findChild<FocusRing*>();
            CHECK(ring->isVisible());
            CHECK(ring->geometry().contains(QRect(widget->mapTo(test.page.get(), QPoint()), widget->size())));
            test.press(Qt::Key_Tab);
        }
        return order;
    };
    const QString keepass = "remove:org.keepassxc.keepassxc";
    CHECK(around() == QStringList{"privacyItem", "appearanceItem", keepass, "addProgram", "moreLimits", "pause5Minutes", "pause1Hour", "pauseOpen", "generalItem", "historyItem", "hotkeysItem"});

    goTo("addProgram");
    test.press(Qt::Key_Return);
    test.programDialog();
    REQUIRE(eventually([&] { return test.dialog()->isActiveWindow(); }));
    test.press(Qt::Key_Escape); // the dialog first
    REQUIRE(eventually([&] { return !test.dialog() && test.page->isActiveWindow(); }));
    CHECK(test.page->isVisible());
    CHECK(focused() == u"addProgram");
    test.press(Qt::Key_Return);
    test.find("not");
    REQUIRE(eventually([&] { return test.dialog()->isActiveWindow(); }));
    test.press(Qt::Key_Down);
    test.press(Qt::Key_Return);
    test.question();
    REQUIRE(eventually([&] { return test.dialog()->isActiveWindow() && focused() == u"cancel"; }));
    test.press(Qt::Key_Return);
    REQUIRE(eventually([&] { return !test.dialog() && test.page->isActiveWindow(); }));
    CHECK(test.isExcluded(notes.id));
    CHECK(test.stored() == QStringList{"a"});

    goTo("remove:" + notes.id);
    test.press(Qt::Key_Space);
    CHECK_FALSE(test.isExcluded(notes.id));
    CHECK(focused() == "putBack:" + notes.id);
    test.press(Qt::Key_Space);
    CHECK(test.isExcluded(notes.id));
    CHECK(focused() == "remove:" + notes.id);
    goTo("privacyItem");
    const QStringList order = around();
    CHECK(order.indexOf(keepass) < order.indexOf("delete:" + notes.id));
    CHECK(order.indexOf("delete:" + notes.id) + 1 == order.indexOf("remove:" + notes.id));
    CHECK(order.indexOf("remove:" + notes.id) + 1 == order.indexOf("addProgram"));

    goTo("pause1Hour");
    test.press(Qt::Key_Space);
    CHECK(test.recording->isPaused());
    goTo("resume");
    test.press(Qt::Key_Space);
    CHECK_FALSE(test.recording->isPaused());
    test.press(Qt::Key_Escape);
    CHECK_FALSE(test.page->isVisible());
}
