#include "settings.hpp"
#include "hotkey_rules.hpp"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QSettings>
#include <QStandardPaths>

#include <algorithm>

namespace clip::app {

namespace {

constexpr qint64 megabyte = 1'000'000;
constexpr qint64 mostDays = 36'500;
constexpr qint64 mostEntries = 10'000'000;
constexpr qint64 mostMegabytes = 10'000'000;
constexpr qint64 copyMegabyte = 1'024 * 1'024;
constexpr qint64 mostCopyMegabytes = 64;
constexpr int mostPrograms = 500;
constexpr qsizetype longestId = 200;

const QString daysKey = QStringLiteral("history/keepDays");
const QString pictureDaysKey = QStringLiteral("history/keepPicturesDays");
const QString entriesKey = QStringLiteral("history/maxEntries");
const QString megabytesKey = QStringLiteral("history/maxMegabytes");
const QString sizeToldKey = QStringLiteral("history/sizeToldMegabytes");
const QString appearanceGroup = QStringLiteral("appearance/");
// Not "general": QSettings keeps that name for keys without a group and would not find them again.
const QString trayIconKey = QStringLiteral("program/trayIcon");
const QString choiceKey = QStringLiteral("program/choice");
const QString formattingKey = QStringLiteral("program/formatting");
const QString maxCopyKey = QStringLiteral("history/maxCopyMegabytes");
const QString removedManagersKey = QStringLiteral("privacy/removedManagers");
const QString programsKey = QStringLiteral("privacy/programs");
const QString namelessToldKey = QStringLiteral("privacy/namelessTold");
const QString nameKey = QStringLiteral("name");
const QString idsKey = QStringLiteral("ids");

// Beside them are the notes of the hotkeys on Plasma, which keeps the combinations itself.
QString hotkeyKey(Function function)
{
    switch (function) {
    case Function::Quick: return QStringLiteral("hotkeys/quickKeys");
    case Function::History: return QStringLiteral("hotkeys/historyKeys");
    case Function::Plain: return QStringLiteral("hotkeys/plainKeys");
    case Function::Pause: return QStringLiteral("hotkeys/pauseKeys");
    }
    Q_UNREACHABLE_RETURN({});
}

std::optional<qint64> number(const QSettings& file, const QString& key, qint64 most)
{
    bool isNumber = false;
    const qint64 value = file.value(key).toString().toLongLong(&isNumber);
    return isNumber && value >= 1 && value <= most ? std::optional(value) : std::nullopt;
}

// The words in the file.
QMap<QString, QString> wordsOf(const General& general)
{
    return {{trayIconKey, general.hasTray ? QStringLiteral("true") : QStringLiteral("false")},
            {choiceKey, general.choosing.pastes ? QStringLiteral("paste") : QStringLiteral("copy")},
            {formattingKey, general.choosing.isPlain ? QStringLiteral("leave") : QStringLiteral("keep")}};
}

// The user's own ones. An item that cannot be used is left out, and the others stay.
QList<Exclusion> programsIn(QSettings& file)
{
    QList<Exclusion> result;
    const int size = std::min(file.beginReadArray(programsKey), mostPrograms);
    for (int i = 0; i < size; ++i) {
        file.setArrayIndex(i);
        Exclusion program{.name = file.value(nameKey).toStringList().join(QStringLiteral(", ")), .ids = {}};
        for (const QString& id : file.value(idsKey).toStringList()) {
            if (!id.trimmed().isEmpty() && id.size() <= longestId && !program.covers(id))
                program.ids << id;
        }
        if (program.ids.isEmpty())
            continue;
        if (program.name.isEmpty())
            program.name = program.ids.first();
        result << program;
    }
    file.endArray();
    return result;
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
    m_maxCopyBytes = mostCopyMegabytes * copyMegabyte;
    if (!QFileInfo::exists(m_path))
        return;
    {
        QSettings file(m_path, QSettings::IniFormat);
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
            readGeneral(file);
            readHotkeys(file);
            m_maxCopyBytes = number(file, maxCopyKey, mostCopyMegabytes).value_or(mostCopyMegabytes) * copyMegabyte;
            m_removedManagers = file.value(removedManagersKey).toStringList();
            m_programs = programsIn(file);
            m_isNamelessTold = file.value(namelessToldKey).toBool();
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
    change();
}

QList<Exclusion> Settings::exclusions() const
{
    QList<Exclusion> result;
    for (const Exclusion& manager : knownManagers()) {
        if (!m_removedManagers.contains(manager.key))
            result << manager;
    }
    return result + m_programs;
}

void Settings::exclude(const Exclusion& exclusion)
{
    if (exclusion.isKnown()) {
        if (m_removedManagers.removeAll(exclusion.key) == 0)
            return;
    } else {
        if (exclusion.ids.isEmpty() || m_programs.contains(exclusion) || m_programs.size() >= mostPrograms)
            return;
        m_programs << exclusion;
    }
    change();
}

void Settings::include(const Exclusion& exclusion)
{
    if (exclusion.isKnown()) {
        if (m_removedManagers.contains(exclusion.key))
            return;
        m_removedManagers << exclusion.key;
    } else if (!m_programs.removeOne(exclusion)) {
        return;
    }
    change();
}

void Settings::setMaxCopyBytes(qint64 bytes)
{
    bytes = std::clamp(bytes / copyMegabyte, qint64(1), mostCopyMegabytes) * copyMegabyte;
    if (bytes == m_maxCopyBytes && !m_isSaveFailing)
        return;
    m_maxCopyBytes = bytes;
    change();
}

void Settings::change()
{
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
            m_knownAppearance << key;
    }
    m_appearance = appearance;
    change();
}

void Settings::readAppearance(const QSettings& file)
{
    QMap<QString, QString> words = wordsOf(Appearance());
    for (auto&& [key, word] : words.asKeyValueRange())
        word = file.value(appearanceGroup + key).toString();
    m_appearance = appearanceOf(words);
    for (const auto& [key, word] : wordsOf(m_appearance).asKeyValueRange()) {
        if (words.value(key) == word)
            m_knownAppearance << key;
    }
}

// As with writeGeneral().
void Settings::writeAppearance(QSettings& file) const
{
    const QMap<QString, QString> words = wordsOf(m_appearance);
    for (const QString& key : m_knownAppearance)
        file.setValue(appearanceGroup + key, words.value(key));
}

void Settings::setGeneral(const General& general)
{
    if (general == m_general && !m_isSaveFailing)
        return;
    const QMap<QString, QString> before = wordsOf(m_general), now = wordsOf(general);
    for (const auto& [key, word] : now.asKeyValueRange()) {
        if (word != before.value(key))
            m_knownGeneral << key;
    }
    m_general = general;
    change();
}

void Settings::readGeneral(const QSettings& file)
{
    m_general.hasTray = file.value(trayIconKey).toString() != u"false";
    m_general.choosing = {.pastes = file.value(choiceKey).toString() != u"copy", .isPlain = file.value(formattingKey).toString() == u"leave"};
    for (const auto& [key, word] : wordsOf(m_general).asKeyValueRange()) {
        if (file.value(key).toString() == word)
            m_knownGeneral << key;
    }
}

// Leaves out words that this version does not know, or they would be lost, and what nobody has ever set.
void Settings::writeGeneral(QSettings& file) const
{
    const QMap<QString, QString> words = wordsOf(m_general);
    for (const QString& key : m_knownGeneral)
        file.setValue(key, words.value(key));
}

void Settings::readHotkeys(const QSettings& file)
{
    for (const Function function : {Function::Quick, Function::History, Function::Plain, Function::Pause}) {
        const QVariant value = file.value(hotkeyKey(function)); // a comma without quotes makes it a list
        if (value.typeId() != QMetaType::QString)
            continue;
        const QString words = value.toString();
        const QKeySequence keys = QKeySequence::fromString(words, QKeySequence::PortableText);
        if (words.isEmpty() || (keys.toString(QKeySequence::PortableText) == words && !refusalOf(keys)))
            m_hotkeys[function] = keys;
    }
}

void Settings::setHotkeys(const Combinations& combinations)
{
    for (const auto& [function, keys] : combinations.asKeyValueRange()) {
        m_hotkeys[function] = keys;
        m_changedHotkeys << function;
    }
    save();
}

void Settings::setNamelessTold(bool on)
{
    if (on == m_isNamelessTold)
        return;
    m_isNamelessTold = on;
    save();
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
    writeGeneral(file);
    for (const Function function : std::as_const(m_changedHotkeys)) {
        if (const QKeySequence keys = hotkey(function); keys == defaultHotkey(function))
            file.remove(hotkeyKey(function));
        else
            file.setValue(hotkeyKey(function), keys.toString(QKeySequence::PortableText));
    }
    put(maxCopyKey, m_maxCopyBytes < mostCopyMegabytes * copyMegabyte ? std::optional(m_maxCopyBytes / copyMegabyte) : std::nullopt);
    if (m_removedManagers.isEmpty())
        file.remove(removedManagersKey);
    else
        file.setValue(removedManagersKey, m_removedManagers);
    if (m_isNamelessTold)
        file.setValue(namelessToldKey, true);
    else
        file.remove(namelessToldKey);
    file.remove(programsKey); // also what a longer list has left
    if (!m_programs.isEmpty()) {
        file.beginWriteArray(programsKey, static_cast<int>(m_programs.size()));
        for (int i = 0; i < m_programs.size(); ++i) {
            file.setArrayIndex(i);
            file.setValue(nameKey, m_programs[i].name);
            file.setValue(idsKey, m_programs[i].ids);
        }
        file.endArray();
    }
    file.sync();
    QFile::setPermissions(m_path, forUser);
    const bool isFailing = file.status() != QSettings::NoError;
    if (std::exchange(m_isSaveFailing, isFailing) != isFailing)
        emit saveFailed(isFailing);
}

} // namespace clip::app
