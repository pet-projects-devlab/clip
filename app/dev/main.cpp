// The window of Clip with invented data in a temporary folder. It cannot reach a real history: it takes no path.
#include "help_window.hpp"
#include "main_window.hpp"
#include "sample_data.hpp"
#include "settings_window.hpp"
#include "tray.hpp"

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QScrollBar>
#include <QTextBrowser>
#include <QTemporaryDir>

#include <cstdio>
#include <memory>
#include <utility>

using namespace clip;
using namespace clip::app;

namespace {

struct Options {
    int entries = samplesByHand();
    Language language = Language::Russian;
    bool isDamaged = false;
    QStringList added = {};
    bool isLarge = false; // the size of the history is invented too
    bool isAtHome = false; // the files of the sample are shown as if they were in the home folder
    Appearance appearance = {};
};

// For the settings: a desktop on which everything works, but Win+E belongs to somebody. None of the real ones is asked for.
class SampleHotkeys : public Hotkeys {
public:
    Kind kind() const override { return Kind::Plasma; }
    HotkeyState state(Function function) const override { return {.works = m_has.value(function), .wanted = m_has.value(function)}; }

protected:
    void apply(const Combinations& whole, Answered answered) override
    {
        Refusals refusals;
        for (const auto& [function, keys] : whole.asKeyValueRange()) {
            if (keys == QKeySequence(Qt::META | Qt::Key_E))
                refusals[function] = {.isTaken = true, .owner = QStringLiteral("Dolphin"), .ownerFunction = QStringLiteral("Dolphin")};
            else
                m_has[function] = keys;
        }
        answered(refusals);
    }

private:
    Combinations m_has{{Function::Quick, defaultHotkey(Function::Quick)}, {Function::History, defaultHotkey(Function::History)}};
};

class SamplePasting : public NoPasteDesktop {
public:
    Access access() const override { return Access::Ready; }
};

// A window on its own new history.
class Sample {
public:
    Sample(const Options& options, AppearanceSource& scheme, const Clock& clock)
        : m_folder(QDir::tempPath() + "/clip-sample-XXXXXX"), m_wording(options.language)
    {
        scheme.choose(options.appearance);
        const QString path = m_folder.path() + "/clip/history.db", home = m_folder.path() + "/home", programs = m_folder.path() + "/programs";
        if (options.isAtHome)
            qputenv("HOME", home.toUtf8());
        {
            auto opened = HistoryStore::open(path);
            if (!m_folder.isValid() || !opened || !fillSample(*opened.value().store, clock(), options.entries, home, options.added)
                || !installPrograms(programs)) {
                std::fputs("clip-sample: cannot write the sample history\n", stderr);
                std::exit(1);
            }
        }
        if (options.isDamaged) {
            QFile file(path);
            if (file.open(QIODevice::ReadWrite))
                file.write(QByteArray(4'096, 'x'));
        }
        m_service = std::make_unique<HistoryService>(path);
        Outside outside;
        outside.markFolder = m_folder.path() + "/marks"; // not that of a real Clip
        outside.readPrograms = [programs] { return recorder::DesktopEntries::read({programs}, {}); };
        m_window = std::make_unique<MainWindow>(*m_service, scheme, m_wording, clock, MainWindow::Timings(), outside);
        m_settings = std::make_unique<Settings>(m_folder.path() + "/clip.conf");
        m_settings->setAppearance(options.appearance);
        QObject::connect(m_settings.get(), &Settings::changed, m_window.get(), [this, &scheme, system = options.language] {
            const Appearance& now = m_settings->appearance();
            m_wording.setLanguage(now.language == LanguageChoice::System ? system
                                      : now.language == LanguageChoice::Russian ? Language::Russian : Language::English);
            scheme.choose(now);
        });
        Retention::Times times;
        times.wallMs = [clock] { return clock().toMSecsSinceEpoch(); };
        if (options.isLarge) {
            times.bytes = [] { return qint64(1'040'000'000); };
            times.everyMs = 100;
        }
        m_retention = std::make_unique<Retention>(*m_service, nullptr, *m_settings, times);
        m_window->attach(*m_retention);
        QObject::connect(m_window.get(), &MainWindow::settingsWanted, m_window.get(), [this, clock](SettingsPage page) {
            if (!m_page)
                m_page = std::make_unique<SettingsWindow>(
                    GeneralPage::Sources{.settings = *m_settings, .autostart = *m_autostart, .hotkeys = m_hotkeys, .recording = nullptr, .paste = m_pasting,
                                         .isGnome = false, .isPlasmaWayland = true, .desktop = QStringLiteral("KDE Plasma, Wayland")},
                    *m_retention, m_window->icons(), m_window->scheme(), m_wording, clock);
            m_page->showPage(page);
            m_page->show();
            m_page->activateWindow();
        });
        // Never the real ones: this is also started on a real desktop.
        const QString system = m_folder.path() + "/autostart-system";
        QFile entry(system + "/org.clip.Clip.desktop");
        if (QDir().mkpath(system) && entry.open(QIODevice::WriteOnly))
            entry.write("[Desktop Entry]\nType=Application\nName=Clip\nExec=clip --background\n");
        m_autostart = std::make_unique<Autostart>(m_folder.path() + "/autostart", QStringList{system});
        m_window->openHistory();
        m_window->showFresh();
    }
    MainWindow& window() { return *m_window; }
    HistoryService& service() { return *m_service; }
    Retention& retention() { return *m_retention; }
    SettingsWindow* page() { return m_page.get(); }
    // Presses keys in a field of the settings.
    void enter(const char* field, QKeyCombination keys)
    {
        auto* widget = m_page->findChild<QPushButton*>(QString::fromLatin1(field));
        widget->setFocus();
        widget->click(); // nothing if it waits already
        for (const QEvent::Type type : {QEvent::KeyPress, QEvent::KeyRelease}) {
            QKeyEvent event(type, keys.key(), keys.keyboardModifiers());
            QApplication::sendEvent(widget, &event);
        }
    }
    template <class T>
    T* child(const char* name) { return m_window->findChild<T*>(QString::fromLatin1(name)); }

private:
    QTemporaryDir m_folder; // goes last
    Wording m_wording;
    std::unique_ptr<HistoryService> m_service;
    std::unique_ptr<Settings> m_settings;
    std::unique_ptr<Autostart> m_autostart;
    SampleHotkeys m_hotkeys;
    SamplePasting m_pasting;
    std::unique_ptr<Retention> m_retention;
    std::unique_ptr<MainWindow> m_window;
    std::unique_ptr<SettingsWindow> m_page;
};

void letPass(int ms)
{
    QElapsedTimer clock;
    clock.start();
    while (clock.elapsed() < ms)
        QCoreApplication::processEvents(QEventLoop::AllEvents | QEventLoop::WaitForMoreEvents, 10);
}

template <class Condition>
void waitFor(Condition condition)
{
    QElapsedTimer clock;
    clock.start();
    while (!condition()) {
        if (clock.elapsed() > 20'000) {
            std::fputs("clip-sample: the window did not get ready\n", stderr);
            std::exit(1);
        }
        letPass(10);
    }
}

void press(Sample& sample, Qt::Key key)
{
    for (const QEvent::Type type : {QEvent::KeyPress, QEvent::KeyRelease}) {
        QKeyEvent event(type, key, Qt::NoModifier);
        QApplication::sendEvent(sample.child<QLineEdit>("search"), &event);
    }
}

// The looks of the tray icon on a light and a dark panel: in 22 and 64 pixels, and the small one enlarged.
QPixmap trayLooks()
{
    QPixmap sheet(1'200, 400);
    QPainter painter(&sheet);
    int top = 0;
    for (const QColor& panel : {QColor(0xef, 0xf0, 0xf1), QColor(0x2a, 0x2e, 0x32)}) {
        painter.fillRect(0, top, sheet.width(), 200, panel);
        int left = 30;
        for (const TrayLook look : {TrayLook::Recording, TrayLook::Paused, TrayLook::Trouble}) {
            const QPixmap small = trayIcon(look).pixmap(QSize(22, 22), 1.0);
            painter.drawPixmap(left, top + 89, small);
            painter.drawPixmap(left + 50, top + 68, trayIcon(look).pixmap(QSize(64, 64), 1.0));
            painter.drawPixmap(left + 150, top + 23, small.scaled(154, 154));
            left += 390;
        }
        top += 200;
    }
    return sheet;
}

HelpFacts helpFacts(HelpDesktop desktop, const Wording& wording)
{
    return {.desktop = desktop, .quick = QStringLiteral("Ctrl+Alt+V"), .history = QStringLiteral("Ctrl+Alt+H"), .enter = HelpFacts::Enter::Pastes,
            .hasHotkeys = true, .maxCopy = wording.size(64'000'000), .gnomeVersions = gnomeVersions(wording), .version = QStringLiteral("0.10.1")};
}

// The help as a window: on both desktops, with large text, and as small as it gets.
void takeHelpPictures(const QString& folder, AppearanceSource& scheme, bool isDark)
{
    scheme.set(isDark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
    QApplication::setPalette(paletteOf(scheme.look().colours())); // as the main window does it
    const QString theme = isDark ? "dark" : "light";
    for (const Language language : {Language::Russian, Language::English}) {
        const Wording wording(language);
        const QString suffix = '-' + theme + (language == Language::English ? "-english.png" : ".png");
        struct Case { const char* name; HelpDesktop desktop; const char* part; TextSize size; bool isSmallest; };
        for (const Case& c : {Case{"help-plasma", HelpDesktop::Plasma, "paste", TextSize::Normal, false}, Case{"help-gnome", HelpDesktop::Gnome, "gnome", TextSize::Normal, false},
                              Case{"help-large", HelpDesktop::Plasma, "passwords", TextSize::Large, false}, Case{"help-smallest", HelpDesktop::Gnome, "keys", TextSize::Normal, true}}) {
            scheme.choose({.textSize = c.size});
            HelpWindow help(helpFacts(c.desktop, wording), scheme, wording);
            help.showPart(QString::fromLatin1(c.part));
            help.show();
            if (c.isSmallest)
                help.resize(help.minimumSize());
            letPass(50);
            if (!help.grab().save(folder + '/' + c.name + suffix))
                std::exit(1);
        }
    }
    scheme.choose({});

    // Each part for all desktops, as tall as its text.
    for (const Language language : {Language::Russian, Language::English}) {
        const Wording wording(language);
        HelpWindow help(helpFacts(HelpDesktop::Plasma, wording), scheme, wording);
        help.findChild<QAbstractButton*>("forAllDesktops")->click();
        help.show();
        auto* text = help.findChild<QTextBrowser*>("text");
        for (const HelpPart& part : builtInHelp(language).parts) {
            help.showPart(part.id);
            const int height = help.height();
            help.resize(help.width(), height + text->verticalScrollBar()->maximum());
            letPass(20);
            if (!text->grab().save(folder + "/help-part-" + part.id + '-' + theme + (language == Language::English ? "-english.png" : ".png")))
                std::exit(1);
            help.resize(help.width(), height);
        }
    }
}

void useFontOfMockups()
{
    QFont font = QApplication::font();
    font.setPixelSize(15);
    QApplication::setFont(font);
}

void takePictures(const QString& folder)
{
    if (!trayLooks().save(folder + "/tray-looks.png"))
        std::exit(1);
    const Clock day = [] { return QDateTime(QDate(2026, 12, 27), QTime(15, 0)); };
    AppearanceSource scheme;
    const auto ready = [&](Sample& sample) {
        waitFor([&] { return sample.window().isPreviewUpToDate() || (sample.window().isUpToDate() && sample.child<QWidget>("message")->isVisible()); });
        waitFor([&] { return !sample.child<QLabel>("count")->text().isEmpty(); });
        // Thumbnails and the states of files come one after another.
        qsizetype thumbnails = -1;
        while (std::exchange(thumbnails, sample.window().contents().pictureCount()) != thumbnails)
            letPass(300);
    };
    const auto save = [&](Sample& sample, const QString& name) {
        ready(sample);
        QPixmap picture = sample.window().grab();
        if (QWidget* menu = QApplication::activePopupWidget()) {
            const QPoint corner = sample.window().mapFromGlobal(menu->pos());
            QPixmap whole(picture.size().expandedTo(QSize(corner.x() + menu->width() + 10, 0)));
            whole.fill(Qt::gray);
            QPainter painter(&whole);
            painter.drawPixmap(0, 0, picture);
            painter.drawPixmap(corner, menu->grab());
            painter.end();
            picture = whole;
        }
        if (!picture.save(folder + '/' + name + ".png")) {
            std::fprintf(stderr, "clip-sample: cannot write to %s\n", qPrintable(folder));
            std::exit(1);
        }
    };
    for (const bool dark : {false, true}) {
        scheme.set(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
        const QString theme = dark ? "dark" : "light";
        takeHelpPictures(folder, scheme, dark);
        {
            Sample sample({.isAtHome = true}, scheme, day);
            auto* search = sample.child<QLineEdit>("search");
            const auto select = [&](const QString& title) {
                auto* list = sample.child<EntryView>("list");
                for (int row = 0; row < list->model()->rowCount(); ++row) {
                    if (list->model()->index(row, 0).data().toString().startsWith(title)) {
                        list->setCurrentIndex(list->model()->index(row, 0));
                        return;
                    }
                }
                std::fprintf(stderr, "clip-sample: no entry %s\n", qPrintable(title));
                std::exit(1);
            };
            ready(sample);
            search->setText(QStringLiteral("договор"));
            save(sample, "search-" + theme);
            search->setText(QStringLiteral("абракадабра"));
            save(sample, "nothing-found-" + theme);
            search->clear();
            ready(sample);
            select(QStringLiteral("Порядок оплаты"));
            save(sample, "formatted-" + theme);
            select(QStringLiteral("Прошу согласовать"));
            save(sample, "not-installed-" + theme);
            sample.child<QPushButton>("program")->click();
            waitFor([] { return QApplication::activePopupWidget() != nullptr; });
            save(sample, "program-filter-" + theme);
            QApplication::activePopupWidget()->close();
            for (const auto& [title, name] : {std::pair("Картинка 1600", "picture"), std::pair("Картинка 800", "picture-not-shown"),
                                              std::pair("Картинка 600", "picture-transparent")}) {
                select(QString::fromUtf8(title));
                save(sample, name + ('-' + theme));
            }
            sample.child<QPushButton>("chipFiles")->click();
            ready(sample);
            for (const auto& [title, name] : {std::pair("Договор поставки", "file"), std::pair("3 файла", "files"), std::pair("230 файлов", "many-files"),
                                              std::pair("Коммерческое", "file-not-found"), std::pair("Отчёт за", "file-changed")}) {
                select(QString::fromUtf8(title));
                save(sample, name + ('-' + theme));
            }
            sample.child<QPushButton>("chipAll")->click();
            ready(sample);
            select(QStringLiteral("Созвон"));
            press(sample, Qt::Key_Delete);
            press(sample, Qt::Key_Delete);
            waitFor([&] { return sample.child<QLabel>("undoOffer")->isVisible(); });
            save(sample, "undo-" + theme);
        }
        for (const Language language : {Language::Russian, Language::English}) {
            const QString suffix = theme + (language == Language::English ? "-english" : "");
            Sample sample({.language = language, .isLarge = true, .isAtHome = true}, scheme, day);
            waitFor([&] { return sample.child<QLabel>("historyLarge")->isVisible(); });
            save(sample, "history-large-" + suffix);
            emit sample.window().settingsWanted(SettingsPage::History);
            waitFor([&] { return sample.retention().overview().has_value(); });
            const auto saveWidget = [&](QWidget* widget, const QString& name) {
                letPass(200);
                if (!widget->grab().save(folder + '/' + name + '-' + suffix + ".png"))
                    std::exit(1);
            };
            saveWidget(sample.page(), "settings-history");
            emit sample.window().settingsWanted();
            saveWidget(sample.page(), "settings-general");
            emit sample.window().settingsWanted(SettingsPage::Hotkeys);
            saveWidget(sample.page(), "settings-hotkeys");
            sample.enter("quickKeys", Qt::META | Qt::Key_E);
            saveWidget(sample.page(), "settings-hotkeys-taken");
            sample.enter("quickKeys", Qt::META | Qt::Key_B);
            saveWidget(sample.page(), "settings-hotkeys-changed");
            emit sample.window().settingsWanted(SettingsPage::Appearance);
            saveWidget(sample.page(), "settings-appearance");
            emit sample.window().settingsWanted(SettingsPage::General);
            for (int i = 0; i < 2; ++i) // it changes only files of the sample
                sample.page()->findChild<QAbstractButton*>("autostart")->click();
            emit sample.window().settingsWanted(SettingsPage::History);
            const auto question = [&](const char* button, const char* name) {
                sample.page()->findChild<QPushButton*>(QString::fromLatin1(button))->click();
                const auto dialog = [] { return QApplication::activeModalWidget(); };
                waitFor([&] { return dialog() && !dialog()->findChild<QLabel*>("question")->text().isEmpty(); });
                saveWidget(dialog(), name);
                dialog()->close();
                waitFor([&] { return !dialog(); });
            };
            question("clearPart", "question-clear");
            question("deleteAll", "question-delete-all");
            sample.page()->findChild<QPushButton*>("keepEntries")->click();
            waitFor([] { return QApplication::activePopupWidget() != nullptr; });
            QWidget* menu = QApplication::activePopupWidget();
            saveWidget(menu, "choices");
            menu->findChildren<QAction*>().last()->trigger(); // the shortest
            menu->close();
            waitFor([] { return QApplication::activeModalWidget() != nullptr; });
            saveWidget(QApplication::activeModalWidget(), "question-limit");
            QApplication::activeModalWidget()->close();
            // Everything that can be said below the rows.
            sample.service().setErasePace(10, 60'000, 60'000);
            sample.service().failErasing(StoreError::DiskFull);
            sample.retention().setKeepRules({.pictureDays = 90, .entries = 10'000});
            HistoryStore::Range today;
            today.fromMs = day().date().startOfDay().toMSecsSinceEpoch();
            sample.retention().clear(today);
            waitFor([&] { return sample.retention().erasingTrouble().has_value(); });
            saveWidget(sample.page(), "settings-waiting");
        }
        for (const auto& [name, appearance] : std::initializer_list<std::pair<const char*, Appearance>>{
                 {"compact", {.density = Density::Compact}},
                 {"without-details", {.hasRowDetails = false}},
                 {"large", {.textSize = TextSize::Large}},
                 {"without-preview", {.hasPreview = false}},
             }) {
            Sample sample({.isAtHome = true, .appearance = appearance}, scheme, day);
            save(sample, name + ('-' + theme));
        }
        {
            Sample sample({.entries = 0}, scheme, day);
            save(sample, "empty-" + theme);
        }
        {
            Sample sample({.isDamaged = true}, scheme, day);
            save(sample, "damaged-" + theme);
        }
    }
    scheme.set(Qt::ColorScheme::Light);
    Sample sample({.language = Language::English}, scheme, day);
    ready(sample);
    sample.child<QLineEdit>("search")->setText(QStringLiteral("договор"));
    save(sample, "search-light-english");
}

} // namespace

int main(int argc, char** argv)
{
    const QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("clip-sample"));
    QApplication::setStyle(QStringLiteral("Fusion"));
    QApplication::setQuitOnLastWindowClosed(false);

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Shows the window of Clip with invented data in a temporary folder."));
    parser.addHelpOption();
    parser.addOptions({
        {"entries", "Number of entries; the first ones are written by hand.", "n", QString::number(samplesByHand())},
        {"add-file", "Add an entry for this file or folder; may be given several times. The file is not opened.", "path"},
        {"theme", "Instead of the desktop's theme: light or dark.", "theme"},
        {"language", "Instead of the system's language: ru or en.", "language"},
        {"text-size", "small, normal or large.", "size", "normal"},
        {"density", "spacious or compact.", "density", "spacious"},
        {"no-row-details", "Hide program and time in the rows."},
        {"no-preview", "Hide the preview."},
        {"damaged", "Start with a damaged history."},
        {"screenshots", "Write pictures of the windows into this folder and end.", "folder"},
        {"help-screenshots", "The same, only of the help.", "folder"},
    });
    parser.process(app);
    bool isNumber = false;
    Options options;
    options.entries = parser.value("entries").toInt(&isNumber);
    options.language = languageFor(parser.isSet("language") ? QStringList(parser.value("language")) : QLocale::system().uiLanguages());
    options.isDamaged = parser.isSet("damaged");
    options.added = parser.values("add-file");
    const QString theme = parser.value("theme"), textSize = parser.value("text-size"), density = parser.value("density");
    options.appearance = appearanceOf({{"textSize", textSize}, {"density", density}});
    options.appearance.hasRowDetails = !parser.isSet("no-row-details");
    options.appearance.hasPreview = !parser.isSet("no-preview");
    if (!isNumber || options.entries < 0 || !QStringList{"", "light", "dark"}.contains(theme)
        || !QStringList{"small", "normal", "large"}.contains(textSize) || !QStringList{"spacious", "compact"}.contains(density))
        parser.showHelp(64);

    if (parser.isSet("screenshots") || parser.isSet("help-screenshots"))
        useFontOfMockups();
    if (parser.isSet("help-screenshots")) {
        AppearanceSource scheme;
        for (const bool isDark : {false, true})
            takeHelpPictures(parser.value("help-screenshots"), scheme, isDark);
        return 0;
    }
    if (parser.isSet("screenshots")) {
        takePictures(parser.value("screenshots"));
        return 0;
    }
    AppearanceSource scheme;
    if (theme.isEmpty())
        scheme.followDesktop();
    else
        scheme.set(theme == u"dark" ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
    Sample sample(options, scheme, [] { return QDateTime::currentDateTime(); });
    QObject::connect(&sample.window(), &MainWindow::closed, &app, &QCoreApplication::quit, Qt::QueuedConnection);
    return QApplication::exec();
}
