#include "helpers.hpp"
#include "picture_reader.hpp"
#include "pictures.hpp"
#include "service_fixture.hpp"

#include <KGlobalAccel>
#include <KSystemClipboard>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDataStream>
#include <QFile>
#include <QLineEdit>
#include <QMimeData>
#include <QSocketNotifier>

#include <xcb/xcb_keysyms.h>

#include <cstdio>
#include <cstdlib>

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

// The same on X11, only for Ctrl+Alt+V, by the place of the key. Says "has" or "taken".
int x11Hotkey()
{
    xcb_connection_t* connection = xcb_connect(nullptr, nullptr);
    const xcb_window_t root = xcb_setup_roots_iterator(xcb_get_setup(connection)).data->root;
    const auto request = xcb_grab_key_checked(connection, 0, root, XCB_MOD_MASK_CONTROL | XCB_MOD_MASK_1, 55, XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC);
    xcb_generic_error_t* error = xcb_request_check(connection, request);
    std::puts(error ? "taken" : "has");
    std::fflush(stdout);
    std::free(error);
    const int code = untilInputEnds();
    xcb_disconnect(connection);
    return code;
}

} // namespace

std::optional<int> runAsHelper(int& argc, char** argv)
{
    const QByteArray mode = argc > 1 ? argv[1] : "";
    if (mode != "--paste" && mode != "--copy" && mode != "--decode" && mode != "--field" && mode != "--plasma-hotkey" && mode != "--x11-hotkey")
        return {};
    const QApplication app(argc, argv);
    if (mode == "--paste")
        return paste();
    if (mode == "--field")
        return field(QString::fromUtf8(argv[2]));
    if (mode == "--plasma-hotkey")
        return plasmaHotkey(QString::fromUtf8(argv[2]), QString::fromUtf8(argv[3]));
    if (mode == "--x11-hotkey")
        return x11Hotkey();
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
