#include "main_window.hpp"
#include "program.hpp"

#include <catch2/catch_session.hpp>

#include <QApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QSocketNotifier>
#include <QTemporaryDir>
#include <QTest>

#include <cstdio>

#include <unistd.h>

using namespace clip::app;

namespace {

// What a test wants to know of the running Clip.
QJsonObject stateOf(ClipApp& program)
{
    MainWindow& window = program.window();
    QJsonArray notices;
    for (const auto* label : window.findChild<Notices*>()->findChildren<QLabel*>()) {
        if (!label->objectName().isEmpty() && label->isVisibleTo(&window))
            notices << label->text();
    }
    const auto* list = window.findChild<QAbstractItemView*>("list");
    int windows = 0;
    for (const QWidget* widget : QApplication::topLevelWidgets())
        windows += widget->isVisible();
    return {{"windows", windows},
            {"ready", window.isUpToDate()},
            {"search", window.findChild<QLineEdit*>("search")->text()},
            {"selected", list->currentIndex().data(Qt::AccessibleTextRole).toString()},
            {"rows", list->model()->rowCount()},
            {"recording", window.findChild<QLabel*>("recordingState")->text()},
            {"notices", notices},
            {"inUse", program.isInUse()},
            {"takingOver", program.isTakingOver()}};
}

void obey(ClipApp& program, const QString& command)
{
    MainWindow& window = program.window();
    const QString name = command.section(' ', 0, 0), value = command.section(' ', 1);
    if (name == "show")
        program.activate({});
    else if (name == "search")
        window.findChild<QLineEdit*>("search")->setText(value);
    else if (name == "key")
        QTest::keySequence(window.findChild<QLineEdit*>("search"), QKeySequence(value));
    else if (name == "minimise")
        window.showMinimized();
    else if (name == "settings")
        program.openSettings();
    else if (name == "help")
        program.openHelp();
    else if (name == "quick")
        program.toggleQuick();
    else if (name == "plain")
        program.pastePlain();
    else if (name == "pause")
        program.recording().setPaused(value == "on");
    else if (name == "pause-minutes")
        program.recording().pauseFor(std::chrono::minutes(value.toInt()));
    else if (name == "close")
        QApplication::closeAllWindows();
}

// Clip as it is, but it does what it reads and answers with its state.
int runAsClip(int argc, char** argv)
{
    return runClip(argc, argv, [](ClipApp& program) {
        auto* input = new QSocketNotifier(0, QSocketNotifier::Read, &program);
        QObject::connect(input, &QSocketNotifier::activated, &program, [&program, input] {
            QByteArray line;
            for (char letter = 0; ::read(0, &letter, 1) == 1 && letter != '\n';)
                line += letter;
            if (line.isEmpty()) { // the end of the input, as in one that was started again
                input->setEnabled(false);
                return;
            }
            obey(program, QString::fromUtf8(line));
            std::puts(QJsonDocument(stateOf(program)).toJson(QJsonDocument::Compact).constData());
            std::fflush(stdout);
        });
    });
}

} // namespace

int main(int argc, char** argv)
{
    if (QByteArray(argv[0]).endsWith("/clip"))
        return runAsClip(argc, argv);
    const QTemporaryDir home;
    if (!home.isValid())
        return 1;
    qputenv("QT_QPA_PLATFORM", "xcb");
    qputenv("HOME", home.path().toUtf8());
    for (const char* folder : {"XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_STATE_HOME"})
        qputenv(folder, (home.path() + u'/' + QString::fromLatin1(folder)).toUtf8());
    int qtArgc = 1;
    const QApplication app(qtArgc, argv);
    return Catch::Session().run(argc, argv);
}
