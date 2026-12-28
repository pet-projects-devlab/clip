#pragma once

#include "appearance.hpp"
#include "clip/history_store.hpp"

#include <QObject>
#include <QSet>
#include <QString>

#include <optional>

class QSettings;

namespace clip::app {

// `clip/clip.conf` in the user's configuration folder.
QString defaultSettingsPath();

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

    const QString m_path;
    KeepRules m_rules;
    qint64 m_sizeTold = 0;
    Appearance m_appearance;
    QSet<QString> m_chosenKeys; // of the appearance, which the user has changed since the start
    bool m_isSaveFailing = false;
    std::optional<QString> m_damagedFile;
};

} // namespace clip::app
