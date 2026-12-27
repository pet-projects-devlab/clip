#include <catch2/catch_session.hpp>

#include <QGuiApplication>
#include <QTemporaryDir>

// Runs all cases inside one QGuiApplication on the test display, away from the user's files.
int main(int argc, char** argv)
{
    const QTemporaryDir home;
    if (!home.isValid())
        return 1;
    qputenv("QT_QPA_PLATFORM", "xcb");
    qputenv("HOME", home.path().toUtf8());
    for (const char* folder : {"XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_STATE_HOME"})
        qputenv(folder, (home.path() + u'/' + QString::fromLatin1(folder)).toUtf8());
    int qtArgc = 1;
    const QGuiApplication app(qtArgc, argv);
    return Catch::Session().run(argc, argv);
}
