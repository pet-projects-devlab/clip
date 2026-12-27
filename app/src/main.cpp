#include "icons.hpp"

#include <QApplication>
#include <QWidget>

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    QWidget window;
    window.setWindowIcon(clip::app::programIcon());
    window.show();
    return QApplication::exec();
}
