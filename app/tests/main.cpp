#include "helpers.hpp"

#include <catch2/catch_session.hpp>

#include <QApplication>
#include <QTemporaryDir>

// Runs all cases inside one QApplication on the test display, away from the user's files and settings.
int main(int argc, char** argv)
{
    if (const auto result = clip::test::runAsHelper(argc, argv))
        return *result;
    const QTemporaryDir home;
    if (!home.isValid())
        return 1;
    qputenv("QT_QPA_PLATFORM", "xcb");
    qputenv("HOME", home.path().toUtf8());
    for (const char* folder : {"XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_STATE_HOME"})
        qputenv(folder, (home.path() + u'/' + QString::fromLatin1(folder)).toUtf8());
    QApplication::setStyle(QStringLiteral("Fusion"));
    int qtArgc = 1;
    const QApplication app(qtArgc, argv);
    QApplication::setQuitOnLastWindowClosed(false);
    return Catch::Session().run(argc, argv);
}
