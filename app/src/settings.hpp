#pragma once

#include "clip/history_store.hpp"

#include <QObject>
#include <QString>

#include <optional>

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

    const QString m_path;
    KeepRules m_rules;
    qint64 m_sizeTold = 0;
    bool m_isSaveFailing = false;
    std::optional<QString> m_damagedFile;
};

} // namespace clip::app
