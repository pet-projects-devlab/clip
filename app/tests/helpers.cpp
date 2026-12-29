#include "helpers.hpp"
#include "help_window.hpp"
#include "hotkey_field.hpp"
#include "hotkeys_page.hpp"
#include "latin_keys.hpp"
#include "main_window.hpp"
#include "picture_reader.hpp"
#include "pictures.hpp"
#include "program_dialog.hpp"
#include "service_fixture.hpp"
#include "settings.hpp"

#include <KGlobalAccel>
#include <KSystemClipboard>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDataStream>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QPointer>
#include <QShortcut>
#include <QSocketNotifier>
#include <QTemporaryDir>
#include <QTextDocumentFragment>
#include <QTextEdit>
#include <QTimer>
#include <QVBoxLayout>

#include <xcb/xcb_keysyms.h>

#include <cstdio>
#include <cstdlib>
#include <utility>

namespace clip::test {

namespace {

int paste()
{
    QMap<QString, QByteArray> found;
    // Not QClipboard: on Wayland it shows nothing to a program without the keyboard.
    KSystemClipboard* clipboard = KSystemClipboard::instance();
    const auto present = [clipboard] { return clipboard->mimeData(QClipboard::Clipboard); };
    (void)QTest::qWaitFor([&] { return present() && !present()->formats().isEmpty(); }, 1'000);
    const QMimeData* data = present();
    if (!data)
        return 1;
    for (const QString& name : data->formats())
        found[name] = data->data(name);
    QFile out;
    if (!out.open(stdout, QIODevice::WriteOnly))
        return 1;
    QDataStream stream(&out);
    stream << found;
    return 0;
}

int copy(const QString& text)
{
    QApplication::clipboard()->setText(text);
    QSocketNotifier parent(0, QSocketNotifier::Read); // ends with the parent's end of the pipe
    QObject::connect(&parent, &QSocketNotifier::activated, qApp, &QCoreApplication::quit);
    QTimer::singleShot(0, qApp, [] {
        std::puts("copied");
        std::fflush(stdout);
    });
    return QApplication::exec();
}

// Decodes one picture for every entry. That of entry 7 ends the program.
int decode(const QString& markFolder, const QStringList& entries)
{
    app::PictureReader reader(markFolder, [](QImageReader& source) { return source.size().width() == 7 ? std::abort(), QImage() : source.read(); });
    qsizetype answers = 0;
    for (const QString& entry : entries) {
        const int number = entry.toInt();
        reader.read({number, pngOf({number, 5}), {100, 100}, false}, &reader, [&answers, number](const QImage& image) {
            std::printf("%d %s\n", number, image.isNull() ? "not shown" : "shown");
            ++answers;
        });
    }
    return QTest::qWaitFor([&] { return answers == entries.size(); }, 10'000) ? 0 : 1;
}

// A window with a field for text. Says what is in the field after each change, and whether the window is active.
int field(const QString& id)
{
    QGuiApplication::setDesktopFileName(id);
    QLineEdit field;
    const auto say = [](const QString& line) {
        std::printf("%s\n", qUtf8Printable(line));
        std::fflush(stdout);
    };
    QObject::connect(&field, &QLineEdit::textChanged, qApp, [&](const QString& text) { say("text " + text); });
    QObject::connect(&field, &QLineEdit::returnPressed, qApp, [&] { say("enter"); });
    QObject::connect(qApp, &QGuiApplication::applicationStateChanged, qApp,
                     [&](Qt::ApplicationState state) { say(state == Qt::ApplicationActive ? "active" : "inactive"); });
    field.setWindowTitle(id);
    field.resize(400, 200);
    field.show();
    QSocketNotifier parent(0, QSocketNotifier::Read);
    QObject::connect(&parent, &QSocketNotifier::activated, qApp, &QCoreApplication::quit);
    return QApplication::exec();
}

int untilInputEnds()
{
    QSocketNotifier parent(0, QSocketNotifier::Read);
    QObject::connect(&parent, &QSocketNotifier::activated, qApp, &QCoreApplication::quit);
    return QApplication::exec();
}

// A program with a hotkey in Plasma. Says "has" and its keys, and "pressed".
int plasmaHotkey(const QString& name, const QString& keys)
{
    QAction action;
    action.setObjectName("other-action");
    action.setText("Other action");
    action.setProperty("componentName", name);
    action.setProperty("componentDisplayName", name);
    const auto say = [](const QString& line) {
        std::printf("%s\n", qUtf8Printable(line));
        std::fflush(stdout);
    };
    QObject::connect(&action, &QAction::triggered, qApp, [&] { say("pressed"); });
    KGlobalAccel::self()->setShortcut(&action, {QKeySequence(keys)}, KGlobalAccel::NoAutoloading);
    say("has " + KGlobalAccel::self()->shortcut(&action).value(0).toString());
    return untilInputEnds();
}

// A window with the field for a combination and one for text, beside the real hotkeys of Clip. Every combination is taken, only
// not this one. Without a combination (Backspace) the field goes, as when its page is built anew.
int hotkeyField(const QString& free)
{
    QGuiApplication::setDesktopFileName("org.example.hotkey");
    const auto say = [](const QString& line) {
        std::printf("%s\n", qUtf8Printable(line));
        std::fflush(stdout);
    };
    const app::Wording wording(app::Language::Russian);
    const QTemporaryDir folder;
    app::Settings settings(folder.filePath("clip.conf"));
    const auto hotkeys = app::Hotkeys::forDesktop(wording, nullptr, settings);
    QObject::connect(hotkeys.get(), &app::Hotkeys::pressed, qApp, [&](app::Function function) {
        say(function == app::Function::History ? "pressed history" : "pressed quick");
    });
    QWidget window;
    QVBoxLayout layout(&window);
    QPointer<app::HotkeyField> field = new app::HotkeyField("hotkey", wording, [&](QWidget* widget) {
        return std::make_unique<app::ShortcutHold>(widget, hotkeys->kind());
    });
    field->setKeys(QKeySequence("Ctrl+Alt+V"));
    QLineEdit text;
    QObject::connect(new QShortcut(QKeySequence(Qt::Key_Escape), &window), &QShortcut::activated, qApp, [&] { say("the window has Esc"); });
    layout.addWidget(field);
    layout.addWidget(&text);
    QObject::connect(&text, &QLineEdit::textChanged, qApp, [&](const QString& now) { say("text " + now); });
    QObject::connect(field, &app::HotkeyField::ended, qApp, [&] { say("ended " + field->text()); });
    QObject::connect(field, &app::HotkeyField::refused, qApp, [&](app::Refusal, const QString& keys) { say("refused " + keys); });
    QObject::connect(field, &app::HotkeyField::chosen, qApp, [&](const QKeySequence& keys) {
        say("chosen " + app::hotkeyText(keys));
        if (keys.isEmpty()) {
            field->deleteLater();
            return;
        }
        const bool isFree = keys == QKeySequence(free);
        if (isFree)
            field->setKeys(keys);
        field->answer(isFree);
    });
    QTimer look;
    QObject::connect(&look, &QTimer::timeout, qApp, [&, before = QString()]() mutable {
        const QString now = field ? field->text() : QStringLiteral("nothing");
        if (now != before)
            say("shows " + now);
        before = now;
    });
    look.start(10);
    QObject::connect(qApp, &QGuiApplication::applicationStateChanged, qApp,
                     [&](Qt::ApplicationState state) { say(state == Qt::ApplicationActive ? "active" : "inactive"); });
    window.resize(400, 200);
    window.show();
    field->setFocus();
    return untilInputEnds();
}

// The page of the hotkeys beside the real ones of Clip, with the settings of XDG_CONFIG_HOME. Says what each row shows, and what is pressed.
int hotkeysPage()
{
    QGuiApplication::setDesktopFileName("org.example.hotkey");
    const auto say = [](const QString& line) {
        std::printf("%s\n", qUtf8Printable(line));
        std::fflush(stdout);
    };
    const app::Wording wording(app::Language::Russian);
    app::Settings settings(qEnvironmentVariable("XDG_CONFIG_HOME") + "/clip/clip.conf");
    const auto hotkeys = app::Hotkeys::forDesktop(wording, nullptr, settings);
    QObject::connect(hotkeys.get(), &app::Hotkeys::pressed, qApp, [&](app::Function function) {
        say("pressed " + QStringList{"quick", "history", "plain", "pause"}.at(static_cast<int>(function)));
    });
    app::HotkeysPageState state;
    app::HotkeysPage page(state, *hotkeys, settings, wording, app::Look(false, QApplication::font()));
    QTimer look;
    QObject::connect(&look, &QTimer::timeout, qApp, [&, before = QMap<QString, QString>()]() mutable {
        for (const auto* field : page.findChildren<app::HotkeyField*>()) {
            const QString row = field->objectName().chopped(4);
            const auto* reason = page.findChild<QLabel*>(row + "Reason");
            const QString now = field->text() + (reason->isVisible() ? " | " + reason->text() : QString());
            if (now != std::exchange(before[row], now))
                say(row + ": " + now);
        }
    });
    look.start(10);
    page.resize(700, 700);
    page.QWidget::show();
    const auto focus = [field = page.findChild<app::HotkeyField*>("quickKeys")] { field->setFocus(); };
    if (hotkeys->canBeSet())
        focus();
    else // the fields come with the answer of Plasma
        QObject::connect(hotkeys.get(), &app::Hotkeys::changed, &page, focus, Qt::SingleShotConnection);
    QObject::connect(qApp, &QGuiApplication::applicationStateChanged, qApp, [&](Qt::ApplicationState now) {
        if (now == Qt::ApplicationActive)
            say("active");
    });
    return untilInputEnds();
}

// One of Clip's windows: "main" with two entries, "help", or "programs", the dialog of the settings with a field for text. Says as JSON
// what a key can change, whenever it changes. Takes lines: "focus <name>", "set <text>" for the field with the keyboard, and "mark" for all in it.
int window(const QByteArray& which)
{
    QGuiApplication::setDesktopFileName("org.example.window");
    const HistoryFile file;
    prepare(file, [](HistoryStore& store) {
        for (const char* text : {"alpha", "beta"})
            (void)store.add(textCopy(text, QDateTime::currentMSecsSinceEpoch()));
    });
    app::HistoryService service(file.path());
    app::AppearanceSource scheme;
    const app::Wording wording(app::Language::Russian);
    app::MainWindow main(service, scheme, wording, [] { return QDateTime::currentDateTime(); }, {});
    int settings = 0;
    QObject::connect(&main, &app::MainWindow::settingsWanted, qApp, [&] { ++settings; });
    std::unique_ptr<QWidget> other;
    main.openHistory();
    if (which == "help")
        other = std::make_unique<app::HelpWindow>(app::HelpFacts{}, scheme, wording);
    else if (which == "programs")
        other = std::make_unique<app::ProgramDialog>(main.icons(), service, QList<app::Exclusion>(), wording, scheme.look(), nullptr);
    const app::LatinKeys keys; // as in the program, after the windows
    QWidget& shown = other ? *other : main;
    other ? shown.show() : main.showFresh();

    QTimer look;
    QObject::connect(&look, &QTimer::timeout, qApp, [&, before = QByteArray()]() mutable {
        QString text, marked;
        const QWidget* focus = QApplication::focusWidget();
        if (const auto* line = qobject_cast<const QLineEdit*>(focus)) {
            text = line->text();
            marked = line->selectedText();
        } else if (const auto* page = qobject_cast<const QTextEdit*>(focus)) {
            text = page->toPlainText().left(20);
            marked = page->textCursor().selection().toPlainText().left(20); // as it is copied
        }
        QStringList entries;
        const auto& list = *static_cast<const app::EntryList*>(main.findChild<app::EntryView*>("list")->model());
        for (int row = 0; row < list.rowCount(); ++row)
            entries << (list.at(row).pinned ? "*" : "") + list.at(row).title;
        const QByteArray now = QJsonDocument(QJsonObject{{"active", shown.isActiveWindow()}, {"focus", focus ? focus->objectName() : QString()},
            {"text", text}, {"marked", marked}, {"entries", entries.join(' ')}, {"settings", settings},
            {"clipboard", QApplication::clipboard()->text().left(20)}}).toJson(QJsonDocument::Compact);
        if (now != before) {
            before = now;
            std::puts(now.constData());
            std::fflush(stdout);
        }
    });
    look.start(10);
    QFile input;
    if (!input.open(stdin, QIODevice::ReadOnly | QIODevice::Unbuffered))
        return 1;
    QSocketNotifier parent(0, QSocketNotifier::Read);
    QObject::connect(&parent, &QSocketNotifier::activated, qApp, [&] {
        const QByteArray line = input.readLine().trimmed();
        auto* field = qobject_cast<QLineEdit*>(QApplication::focusWidget());
        if (line.isEmpty())
            QCoreApplication::quit();
        else if (line.startsWith("focus "))
            shown.findChild<QWidget*>(QString::fromLatin1(line.sliced(6)))->setFocus();
        else if (field && line.startsWith("set"))
            field->setText(QString::fromLatin1(line.sliced(3).trimmed()));
        else if (field && line == "mark")
            field->selectAll();
    });
    return QApplication::exec();
}

// A program with a hotkey on X11, by the place that the key has on the English keyboard. Says "has" or "taken", and "pressed".
int x11Hotkey(const QKeySequence& keys)
{
    quint16 held = 0;
    for (const auto& [modifier, mask] : {std::pair(Qt::ControlModifier, XCB_MOD_MASK_CONTROL), {Qt::AltModifier, XCB_MOD_MASK_1},
                                         {Qt::MetaModifier, XCB_MOD_MASK_4}, {Qt::ShiftModifier, XCB_MOD_MASK_SHIFT}}) {
        if (keys[0].keyboardModifiers() & modifier)
            held |= static_cast<quint16>(mask);
    }
    xcb_connection_t* connection = xcb_connect(nullptr, nullptr);
    const xcb_window_t root = xcb_setup_roots_iterator(xcb_get_setup(connection)).data->root;
    const auto request = xcb_grab_key_checked(connection, 0, root, held, static_cast<xcb_keycode_t>(app::usualPlaceOf(keys[0].key())), XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC);
    xcb_generic_error_t* error = xcb_request_check(connection, request);
    std::puts(error ? "taken" : "has");
    std::fflush(stdout);
    std::free(error);
    QSocketNotifier events(xcb_get_file_descriptor(connection), QSocketNotifier::Read);
    QObject::connect(&events, &QSocketNotifier::activated, qApp, [connection] {
        while (xcb_generic_event_t* event = xcb_poll_for_event(connection)) {
            if ((event->response_type & 0x7f) == XCB_KEY_PRESS)
                std::puts("pressed");
            std::free(event);
        }
        std::fflush(stdout);
    });
    const int code = untilInputEnds();
    xcb_disconnect(connection);
    return code;
}

} // namespace

std::optional<int> runAsHelper(int& argc, char** argv)
{
    const QByteArray mode = argc > 1 ? argv[1] : "";
    if (mode != "--paste" && mode != "--copy" && mode != "--decode" && mode != "--field" && mode != "--plasma-hotkey" && mode != "--x11-hotkey"
        && mode != "--hotkey-field" && mode != "--hotkeys-page" && mode != "--window")
        return {};
    const QApplication app(argc, argv);
    if (mode == "--paste")
        return paste();
    if (mode == "--field")
        return field(QString::fromUtf8(argv[2]));
    if (mode == "--plasma-hotkey")
        return plasmaHotkey(QString::fromUtf8(argv[2]), QString::fromUtf8(argv[3]));
    if (mode == "--hotkey-field")
        return hotkeyField(QString::fromUtf8(argv[2]));
    if (mode == "--hotkeys-page")
        return hotkeysPage();
    if (mode == "--window")
        return window(argv[2]);
    if (mode == "--x11-hotkey")
        return x11Hotkey(QKeySequence(argc > 2 ? QString::fromUtf8(argv[2]) : QStringLiteral("Ctrl+Alt+V")));
    if (mode == "--decode")
        return decode(QString::fromUtf8(argv[2]), QCoreApplication::arguments().sliced(3));
    return copy(QString::fromUtf8(argv[2]));
}

OtherProgram::OtherProgram(const QString& program, const QStringList& arguments, const QStringList& unset)
{
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    for (const QString& name : unset)
        environment.remove(name);
    m_process.setProcessEnvironment(environment);
    m_process.start(program, arguments);
    REQUIRE(m_process.waitForStarted());
}

OtherProgram::~OtherProgram()
{
    m_process.closeWriteChannel();
    if (!m_process.waitForFinished(3'000)) {
        m_process.kill();
        m_process.waitForFinished();
    }
}

int OtherProgram::wait(int ms)
{
    if (!eventually([&] { return m_process.state() == QProcess::NotRunning; }, ms) || m_process.exitStatus() != QProcess::NormalExit)
        return -1;
    return m_process.exitCode();
}

void OtherProgram::waitForOutput()
{
    REQUIRE(eventually([&] { return m_process.bytesAvailable() > 0; }, 10'000));
}

QString thisProgram()
{
    return QCoreApplication::applicationFilePath();
}

QMap<QString, QByteArray> pasted()
{
    OtherProgram other(thisProgram(), {"--paste"});
    REQUIRE(other.wait() == 0);
    const QByteArray output = other.output();
    QMap<QString, QByteArray> found;
    QDataStream stream(output);
    stream >> found;
    return found;
}

} // namespace clip::test
