#pragma once

#include "appearance.hpp"
#include "choosing.hpp"
#include "clip/history_store.hpp"
#include "excluded_programs.hpp"
#include "hotkeys.hpp"

#include <QObject>
#include <QSet>
#include <QString>

#include <optional>

class QSettings;

namespace clip::app {

// `clip/clip.conf` in the user's configuration folder.
QString defaultSettingsPath();

// The page "Общие".
struct General {
    bool hasTray = true;
    Choosing choosing = {};
    bool operator==(const General&) const = default;
};

// The pages of the settings window.
enum class SettingsPage { General, History, Hotkeys, Privacy, Appearance };

// What the user has set. Only the one running Clip may use it, because a damaged file is renamed. Changes are used and
// written at once; settings that this version does not know stay in the file.
class Settings : public QObject {
    Q_OBJECT
public:
    explicit Settings(QString path);

    // No limits unless the user has set them. A value in the file that cannot be used means no limit too.
    const KeepRules& keepRules() const { return m_rules; }
    void setKeepRules(const KeepRules& rules);

    // How Clip looks. A value in the file that cannot be used counts as the default and stays there until the user changes it.
    const Appearance& appearance() const { return m_appearance; }
    void setAppearance(const Appearance& appearance);
    // A value in the file that cannot be used counts as the default and stays there until the user changes it.
    const General& general() const { return m_general; }
    void setGeneral(const General& general);

    // The combinations in sessions of X11 without Plasma and on GNOME, the same for both. What the file has but cannot be read
    // or does not suit counts as the default, and stays there until the user changes it.
    QKeySequence hotkey(Function function) const { return m_hotkeys.value(function, defaultHotkey(function)); }
    void setHotkeys(const Combinations& combinations);

    // The programs from which nothing is recorded: the known password managers but those the user has removed, then the
    // user's own.
    QList<Exclusion> exclusions() const;
    void exclude(const Exclusion& exclusion);
    void include(const Exclusion& exclusion);

    // The largest size of one copy: whole megabytes of 1024 x 1024 bytes, up to 64.
    qint64 maxCopyBytes() const { return m_maxCopyBytes; }
    void setMaxCopyBytes(qint64 bytes);

    // Whether the user has dismissed the message that programs cannot be named, since they last could.
    bool isNamelessTold() const { return m_isNamelessTold; }
    void setNamelessTold(bool on);

    // The size of the history that the user has been told last; 0 if none.
    qint64 sizeTold() const { return m_sizeTold; }
    void setSizeTold(qint64 bytes);

    // Whether the last writing failed. The values hold until the end all the same.
    bool isSaveFailing() const { return m_isSaveFailing; }
    // Where a damaged file was put.
    const std::optional<QString>& damagedFile() const { return m_damagedFile; }

signals:
    void changed();
    void saveFailed(bool isFailing); // also when it works again

private:
    void read();
    void save();
    void readAppearance(const QSettings& file);
    void writeAppearance(QSettings& file) const;
    void readGeneral(const QSettings& file);
    void writeGeneral(QSettings& file) const;
    void readHotkeys(const QSettings& file);
    void change(); // saves and tells

    const QString m_path;
    KeepRules m_rules;
    qint64 m_sizeTold = 0;
    Appearance m_appearance;
    QSet<QString> m_knownAppearance; // as m_knownGeneral
    General m_general;
    QSet<QString> m_knownGeneral; // its keys that the file had with a known word, or the user has set
    Combinations m_hotkeys;
    QSet<Function> m_changedHotkeys; // by the user, since the start
    QStringList m_removedManagers; // their keys, also those of a later version
    QList<Exclusion> m_programs;   // the user's own
    qint64 m_maxCopyBytes = 0;     // read() sets it
    bool m_isNamelessTold = false;
    bool m_isSaveFailing = false;
    std::optional<QString> m_damagedFile;
};

} // namespace clip::app
