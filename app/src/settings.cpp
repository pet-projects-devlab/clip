#include "settings.hpp"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>

namespace clip::app {

namespace {

constexpr qint64 megabyte = 1'000'000;
constexpr qint64 mostDays = 36'500;
constexpr qint64 mostEntries = 10'000'000;
constexpr qint64 mostMegabytes = 10'000'000;

const QString daysKey = QStringLiteral("history/keepDays");
const QString pictureDaysKey = QStringLiteral("history/keepPicturesDays");
const QString entriesKey = QStringLiteral("history/maxEntries");
const QString megabytesKey = QStringLiteral("history/maxMegabytes");
const QString sizeToldKey = QStringLiteral("history/sizeToldMegabytes");
const QString appearanceGroup = QStringLiteral("appearance/");

std::optional<qint64> number(const QSettings& file, const QString& key, qint64 most)
{
    bool isNumber = false;
    const qint64 value = file.value(key).toString().toLongLong(&isNumber);
    return isNumber && value >= 1 && value <= most ? std::optional(value) : std::nullopt;
}

// Returns the new name, or nothing if it cannot be renamed.
std::optional<QString> putAside(const QString& path)
{
    const QString base = path + QStringLiteral(".damaged-") + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
    QString name = base;
    for (int number = 2; QFileInfo::exists(name); ++number)
        name = base + u'-' + QString::number(number);
    return QFile::rename(path, name) ? std::optional(name) : std::nullopt;
}

} // namespace

QString defaultSettingsPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QStringLiteral("/clip/clip.conf");
}

Settings::Settings(QString path) : m_path(std::move(path))
{
    read();
}

void Settings::read()
{
    if (!QFileInfo::exists(m_path))
        return;
    {
        const QSettings file(m_path, QSettings::IniFormat);
        const bool isDamaged = file.status() == QSettings::FormatError
            || (file.status() == QSettings::NoError && QFileInfo(m_path).size() > 0 && file.allKeys().isEmpty());
        if (!isDamaged) {
            if (const auto days = number(file, daysKey, mostDays))
                m_rules.days = static_cast<int>(*days);
            if (const auto days = number(file, pictureDaysKey, mostDays))
                m_rules.pictureDays = static_cast<int>(*days);
            m_rules.entries = number(file, entriesKey, mostEntries);
            if (const auto megabytes = number(file, megabytesKey, mostMegabytes))
                m_rules.bytes = *megabytes * megabyte;
            m_sizeTold = number(file, sizeToldKey, mostMegabytes).value_or(0) * megabyte;
            readAppearance(file);
            return;
        }
    }
    m_damagedFile = putAside(m_path);
    if (!m_damagedFile)
        qWarning("clip: the damaged settings file cannot be renamed: %s", qPrintable(m_path));
}

void Settings::setKeepRules(const KeepRules& rules)
{
    if (rules == m_rules && !m_isSaveFailing)
        return;
    m_rules = rules;
    save();
    emit changed();
}

void Settings::setAppearance(const Appearance& appearance)
{
    if (appearance == m_appearance && !m_isSaveFailing)
        return;
    const QMap<QString, QString> before = wordsOf(m_appearance), now = wordsOf(appearance);
    for (const auto& [key, word] : now.asKeyValueRange()) {
        if (word != before.value(key))
            m_chosenKeys << key;
    }
    m_appearance = appearance;
    save();
    emit changed();
}

void Settings::readAppearance(const QSettings& file)
{
    QMap<QString, QString> words = wordsOf({});
    for (auto&& [key, word] : words.asKeyValueRange())
        word = file.value(appearanceGroup + key).toString();
    m_appearance = appearanceOf(words);
}

// Only what the user has set, or a value that this version does not know would be lost.
void Settings::writeAppearance(QSettings& file) const
{
    const QMap<QString, QString> words = wordsOf(m_appearance);
    for (const QString& key : m_chosenKeys)
        file.setValue(appearanceGroup + key, words.value(key));
}

void Settings::setSizeTold(qint64 bytes)
{
    if (bytes == m_sizeTold && !m_isSaveFailing)
        return;
    m_sizeTold = bytes;
    save();
}

void Settings::save()
{
    const QFileInfo info(m_path);
    if (!info.dir().exists()) {
        QDir().mkpath(QFileInfo(info.path()).path());
        QDir().mkdir(info.path(), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }
    constexpr QFile::Permissions forUser = QFile::ReadOwner | QFile::WriteOwner;
    if (!info.exists()) {
        QFile created(m_path); // for the user alone from the beginning
        (void)created.open(QIODevice::WriteOnly | QIODevice::NewOnly, forUser);
    }
    QSettings file(m_path, QSettings::IniFormat);
    // All of them, because an earlier writing may have failed.
    const auto put = [&](const QString& key, std::optional<qint64> value) {
        if (value)
            file.setValue(key, *value);
        else
            file.remove(key);
    };
    put(daysKey, m_rules.days);
    put(pictureDaysKey, m_rules.pictureDays);
    put(entriesKey, m_rules.entries);
    put(megabytesKey, m_rules.bytes ? std::optional(*m_rules.bytes / megabyte) : std::nullopt);
    put(sizeToldKey, m_sizeTold > 0 ? std::optional(m_sizeTold / megabyte) : std::nullopt);
    writeAppearance(file);
    file.sync();
    QFile::setPermissions(m_path, forUser);
    const bool isFailing = file.status() != QSettings::NoError;
    if (std::exchange(m_isSaveFailing, isFailing) != isFailing)
        emit saveFailed(isFailing);
}

} // namespace clip::app
