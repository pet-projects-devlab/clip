#pragma once

#include <QByteArray>
#include <QObject>
#include <QTimer>

#include <memory>

namespace clip::app {

// Brings Clip's own window forward on KDE Wayland when a hotkey has opened it. Plasma gives a hotkey no right to do so
// in the ordinary way, but lets a program with this interface name the window that shall be active. No other window is
// ever addressed, and no title is read.
class PlasmaWindows : public QObject {
    Q_OBJECT
public:
    explicit PlasmaWindows(QByteArray appId = "org.clip.Clip", QObject* parent = nullptr);
    ~PlasmaWindows() override;

    // Asks for the newest window of this program, also if it appears only within the next second. Does nothing where
    // the desktop does not offer it.
    void activateOwn();

    struct Attempt; // one of them; everything it asks the desktop for ends with it

private:
    void end();

    const QByteArray m_appId;
    std::unique_ptr<Attempt> m_attempt;
    QTimer m_limit;
};

} // namespace clip::app
