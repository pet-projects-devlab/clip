#include "program.hpp"

#include <catch2/catch_session.hpp>

#include <QAbstractButton>
#include <QApplication>
#include <QLabel>
#include <QSocketNotifier>
#include <QTemporaryDir>

#include <cstdio>

#include <unistd.h>

namespace {

// "?NAME" prints what this label says to the user, "!NAME" clicks on this button.
void answer(char letter)
{
    QByteArray name;
    for (char next = 0; ::read(0, &next, 1) == 1 && next != '\n';)
        name += next;
    for (QWidget* widget : QApplication::allWidgets()) {
        if (!widget->isVisible() || widget->objectName().toUtf8() != name)
            continue;
        if (auto* button = qobject_cast<QAbstractButton*>(widget); button && letter == '!')
            button->click();
        if (const auto* label = qobject_cast<QLabel*>(widget); label && letter == '?')
            std::printf("%s", label->text().toUtf8().constData());
    }
    std::printf("\n");
    std::fflush(stdout);
}

int runAsQuittingClip(int argc, char** argv)
{
    const QApplication app(argc, argv);
    QSocketNotifier input(0, QSocketNotifier::Read);
    using Show = clip::app::ClipApp::Show;
    const QStringList arguments = QApplication::arguments();
    const Show show = arguments.contains("--quick") ? Show::Quick : arguments.size() == 1 ? Show::Window : Show::Nothing;
    return clip::app::runClip(show, [&](clip::app::ClipApp& program) {
        QObject::connect(&input, &QSocketNotifier::activated, &program, [&] {
            char letter = 0;
            const bool isThere = ::read(0, &letter, 1) == 1; // not at the end of the input, as in one that was started again
            if (isThere && (letter == '?' || letter == '!')) {
                answer(letter);
                return;
            }
            input.setEnabled(false);
            if (isThere)
                program.quit();
        });
    });
}

} // namespace

// Runs all cases inside one QApplication on the test display, away from the user's files.
int main(int argc, char** argv)
{
    if (QByteArray(argv[0]).endsWith("/clip"))
        return runAsQuittingClip(argc, argv);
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
