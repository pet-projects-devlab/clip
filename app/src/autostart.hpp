#pragma once

#include <QString>
#include <QStringList>

#include <optional>

namespace clip::app {

// Whether the desktop starts Clip at the login. Nothing is kept anywhere else than where the desktop looks for it.
class Autostart {
public:
    // The first system folder that has an entry counts.
    Autostart(QString userFolder, QStringList systemFolders);
    static Autostart ofSession();

    enum class State { On, Off, Missing }; // Missing: nothing that could be switched on
    State state() const; // reads the files each time

    // Changes only the user's file, and in it only what switches the entry. Returns the reason if it failed.
    std::optional<QString> set(bool on) const;

private:
    QString m_userFile;
    QStringList m_systemFiles;
};

} // namespace clip::app
