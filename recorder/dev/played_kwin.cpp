// Plays KWin on the bus of this session, with one active window of the program whose id is given. Prints "ready", and
// "reported" when Clip's script has told it. For the tests, which stop it then: a KWin that does not answer.
#include "played_kwin.hpp"

#include <QCoreApplication>
#include <QTimer>

#include <cstdio>

int main(int argc, char** argv)
{
    const QCoreApplication app(argc, argv);
    clip::test::PlayedKWin kwin;
    kwin.activate(app.arguments().value(1));
    std::puts("ready");
    std::fflush(stdout);
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, &app, [&] {
        if (kwin.receiver().isEmpty())
            return;
        timer.stop();
        std::puts("reported");
        std::fflush(stdout);
    });
    timer.start(10);
    return QCoreApplication::exec();
}
