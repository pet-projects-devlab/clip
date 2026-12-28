// A program that takes pastes, for the tests. It prints one line for each event of its window: "active", "inactive",
// "down <scan code>", "up <scan code>", "pasted <format> <size> <SHA-256>" for each format it has read, "closed".
// The input takes "close", "hide" (as programs do that go on in the tray), "minimise" and "show".
#include <KSystemClipboard>

#include <QClipboard>
#include <QCryptographicHash>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMimeData>
#include <QPainter>
#include <QRasterWindow>
#include <QSocketNotifier>
#include <QThread>

#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <dlfcn.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

constexpr quint32 keyV = 47 + 8, keyInsert = 110 + 8, keyCtrl = 29 + 8;

struct Options {
    QString desktopFile = QStringLiteral("org.example.target");
    QString windowClass; // on X11 without a desktop file
    int windows = 1;     // with more, each line begins with the number of the window and ":"
    quint32 key = keyV;
    Qt::KeyboardModifiers modifiers = Qt::ControlModifier;
    QByteArray takes = "all"; // or text, picture, files, nothing
    int freezeMs = 0; // at Ctrl
    int slowMs = 0;   // in the middle of what it reads
    bool isProtected = false;
    bool isGreedy = false;
};
Options options;
bool isReading = false; // the clipboard

void say(const QByteArray& line)
{
    std::printf("%s\n", line.constData());
    std::fflush(stdout);
}

[[noreturn]] void refuse(const char* why)
{
    std::fprintf(stderr, "clip-target: %s\n", why);
    std::exit(64);
}

Options optionsFrom(QStringList arguments)
{
    Options result;
    const auto value = [&] {
        if (arguments.isEmpty())
            refuse("a value is missing");
        return arguments.takeFirst();
    };
    while (!arguments.isEmpty()) {
        const QString option = arguments.takeFirst();
        if (option == "--desktop-file") {
            result.desktopFile = value();
        } else if (option == "--class") {
            result.windowClass = value();
            result.desktopFile.clear();
        } else if (option == "--windows") {
            result.windows = value().toInt();
        } else if (option == "--terminal") { // Ctrl+Shift+V
            result.modifiers = Qt::ControlModifier | Qt::ShiftModifier;
        } else if (option == "--insert") { // Ctrl+Shift+Insert
            result.modifiers = Qt::ControlModifier | Qt::ShiftModifier;
            result.key = keyInsert;
        } else if (option == "--takes") {
            result.takes = value().toUtf8();
        } else if (option == "--freeze") {
            result.freezeMs = value().toInt();
        } else if (option == "--slow") {
            result.slowMs = value().toInt();
        } else if (option == "--protected") { // others do not see its open files
            result.isProtected = true;
        } else if (option == "--greedy") { // no window: reads the clipboard at every change, and once more on SIGUSR1
            result.isGreedy = true;
        } else {
            refuse("unknown option");
        }
    }
    return result;
}

void read(const QMimeData* data, const QByteArray& start)
{
    if (!data)
        return;
    QStringList names;
    if (options.takes == "all")
        names = data->formats();
    else if (options.takes == "text")
        names << "text/plain";
    else if (options.takes == "picture")
        names << "image/png";
    else if (options.takes == "files")
        names << "text/uri-list";
    names.removeAll("application/x-qt-image"); // Qt adds it
    for (const QString& name : std::as_const(names)) {
        if (!data->hasFormat(name))
            continue;
        isReading = true;
        const QByteArray content = data->data(name);
        isReading = false;
        say(start + name.toUtf8() + ' ' + QByteArray::number(content.size()) + ' '
            + QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex());
    }
}

class Window : public QRasterWindow {
public:
    explicit Window(int number) : m_start(options.windows > 1 ? QByteArray::number(number) + ':' : QByteArray())
    {
        setTitle(QStringLiteral("Secret title %1").arg(number)); // which must be found nowhere
        resize(300, 200);
        connect(this, &QWindow::activeChanged, this, [this] { say(m_start + (isActive() ? "active" : "inactive")); });
    }

protected:
    void paintEvent(QPaintEvent*) override { QPainter(this).fillRect(QRect({}, size()), Qt::white); }
    void keyPressEvent(QKeyEvent* event) override
    {
        const quint32 key = event->nativeScanCode();
        say(m_start + "down " + QByteArray::number(key));
        if (key == keyCtrl && options.freezeMs > 0)
            QThread::msleep(static_cast<unsigned long>(options.freezeMs));
        constexpr auto all = Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier;
        if (key == options.key && !event->isAutoRepeat() && (event->modifiers() & all) == options.modifiers)
            read(QGuiApplication::clipboard()->mimeData(), m_start + "pasted ");
    }
    void keyReleaseEvent(QKeyEvent* event) override
    {
        if (!event->isAutoRepeat())
            say(m_start + "up " + QByteArray::number(event->nativeScanCode()));
    }

private:
    const QByteArray m_start;
};

int signalPipe[2];

int runGreedy()
{
    KSystemClipboard* clipboard = KSystemClipboard::instance();
    const auto readAll = [clipboard] { read(clipboard->mimeData(QClipboard::Clipboard), "read "); };
    QObject::connect(clipboard, &KSystemClipboard::changed, qApp, [&](QClipboard::Mode mode) {
        if (mode == QClipboard::Clipboard)
            readAll();
    });
    if (::pipe(signalPipe) != 0)
        return 1;
    std::signal(SIGUSR1, [](int) { [[maybe_unused]] const auto written = ::write(signalPipe[1], "x", 1); });
    QSocketNotifier again(signalPipe[0], QSocketNotifier::Read);
    QObject::connect(&again, &QSocketNotifier::activated, qApp, [&] {
        char byte = 0;
        if (::read(signalPipe[0], &byte, 1) == 1)
            readAll();
    });
    say("ready");
    return QGuiApplication::exec();
}

} // namespace

// Qt reads the clipboard of Wayland with this function. The other program waits meanwhile, as soon as the pipe is full.
extern "C" ssize_t read(int file, void* buffer, size_t size)
{
    using Read = ssize_t(int, void*, size_t);
    static Read* const next = reinterpret_cast<Read*>(::dlsym(RTLD_NEXT, "read"));
    const ssize_t count = next(file, buffer, size);
    struct stat info {};
    if (count > 0 && isReading && options.slowMs > 0 && ::fstat(file, &info) == 0 && S_ISFIFO(info.st_mode))
        ::usleep(static_cast<useconds_t>(std::exchange(options.slowMs, 0)) * 1'000);
    return count;
}

int main(int argc, char** argv)
{
    QStringList arguments;
    for (int i = 1; i < argc; ++i)
        arguments << QString::fromLocal8Bit(argv[i]);
    options = optionsFrom(arguments);
    if (!options.windowClass.isEmpty()) {
        QCoreApplication::setApplicationName(options.windowClass);
        options.desktopFile = options.windowClass.toLower(); // else Qt names this program, and KWin tells only that
    }
    int noArguments = 1;
    const QGuiApplication app(noArguments, argv);
    QGuiApplication::setDesktopFileName(options.desktopFile);
    QGuiApplication::setQuitOnLastWindowClosed(false);
    if (options.isProtected)
        ::prctl(PR_SET_DUMPABLE, 0);

    QSocketNotifier input(0, QSocketNotifier::Read); // ends with the parent's end of the pipe
    std::vector<std::unique_ptr<Window>> windows;
    QByteArray line;
    QObject::connect(&input, &QSocketNotifier::activated, qApp, [&] {
        char letter = 0;
        if (::read(0, &letter, 1) != 1) {
            QCoreApplication::quit();
        } else if (letter != '\n') {
            line += letter;
        } else {
            const QByteArray word = std::exchange(line, {});
            if (windows.empty())
                return;
            if (word == "close")
                windows.front()->close();
            else if (word == "hide")
                windows.front()->hide();
            else if (word == "minimise")
                windows.front()->showMinimized();
            else if (word == "show")
                windows.front()->showNormal();
            say(word == "close" ? "closed" : "done");
        }
    });
    if (options.isGreedy)
        return runGreedy();
    for (int number = 1; number <= options.windows; ++number) {
        windows.push_back(std::make_unique<Window>(number));
        windows.back()->show();
    }
    return QGuiApplication::exec();
}
