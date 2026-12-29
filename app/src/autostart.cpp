#include "autostart.hpp"

#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>
#include <cerrno>
#include <filesystem>

namespace clip::app {

namespace {

constexpr qint64 largestFile = 64 * 1'024;

const QByteArray header = "[Desktop Entry]";
const QByteArray hiddenKey = "Hidden";
const QByteArray gnomeKey = "X-GNOME-Autostart-enabled"; // written by GNOME's tools
const QByteArray execKey = "Exec";
const QByteArray tryExecKey = "TryExec";

// The lines of a desktop file with their line ends, so that all others stay as they are.
class EntryFile {
public:
    explicit EntryFile(const QByteArray& bytes)
    {
        for (qsizetype start = 0; start < bytes.size();) {
            const qsizetype end = bytes.indexOf('\n', start);
            const qsizetype next = end < 0 ? bytes.size() : end + 1;
            m_lines << bytes.mid(start, next - start);
            start = next;
        }
    }

    QByteArray bytes() const { return m_lines.join(); }

    std::optional<QByteArray> value(const QByteArray& key) const
    {
        const QList<qsizetype> lines = linesOf(key);
        if (lines.isEmpty())
            return {};
        const QByteArray& line = m_lines[lines.last()];
        return line.mid(line.indexOf('=') + 1).trimmed();
    }

    // Where the key stands, else at the end of the group.
    void set(const QByteArray& key, const QByteArray& value)
    {
        const QByteArray line = key + '=' + value;
        if (group().first == m_lines.size())
            addGroup();
        const QList<qsizetype> lines = linesOf(key);
        for (const qsizetype i : lines)
            m_lines[i] = line + endOf(m_lines[i]);
        if (!lines.isEmpty())
            return;
        const auto [begin, end] = group();
        qsizetype last = end - 1;
        while (last > begin && m_lines[last].trimmed().isEmpty())
            --last;
        if (endOf(m_lines[last]).isEmpty())
            m_lines[last] += lineEnd();
        m_lines.insert(last + 1, line + lineEnd());
    }

    void remove(const QByteArray& key)
    {
        const QList<qsizetype> lines = linesOf(key);
        for (auto i = lines.crbegin(); i != lines.crend(); ++i)
            m_lines.removeAt(*i);
    }

    bool isOn() const
    {
        return hasCommand() && isProgramThere() && value(hiddenKey) != "true" && value(gnomeKey) != "false";
    }

    bool hasCommand() const { return !value(execKey).value_or(QByteArray()).isEmpty(); }

    bool isProgramThere() const
    {
        const QByteArray program = value(tryExecKey).value_or(QByteArray());
        return program.isEmpty() || !QStandardPaths::findExecutable(QString::fromUtf8(program)).isEmpty();
    }

    // Nothing in it but what hides the entry, as Clip and the desktops write it.
    bool onlyHides() const
    {
        return std::ranges::all_of(m_lines, [](const QByteArray& line) {
            const QByteArray text = line.trimmed(), key = keyOf(line);
            return text.isEmpty() || text == header || text == "Type=Application" || text == "Name=Clip" || key == hiddenKey || key == gnomeKey;
        });
    }

private:
    static QByteArray keyOf(const QByteArray& line)
    {
        const qsizetype sign = line.indexOf('=');
        return sign < 0 ? QByteArray() : line.left(sign).trimmed();
    }
    static QByteArray endOf(const QByteArray& line) { return line.endsWith("\r\n") ? "\r\n" : line.endsWith('\n') ? "\n" : ""; }

    QByteArray lineEnd() const { return !m_lines.isEmpty() && m_lines.first().endsWith("\r\n") ? "\r\n" : "\n"; }

    void addGroup()
    {
        const QByteArray end = lineEnd();
        if (!m_lines.isEmpty() && endOf(m_lines.last()).isEmpty())
            m_lines.last() += end;
        m_lines << header + end << "Type=Application" + end << "Name=Clip" + end;
    }

    // The lines from its header to the next one.
    std::pair<qsizetype, qsizetype> group() const
    {
        const auto isHeader = [](const QByteArray& line) { return line.trimmed().startsWith('['); };
        const auto begin = std::ranges::find_if(m_lines, [](const QByteArray& line) { return line.trimmed() == header; });
        if (begin == m_lines.end())
            return {m_lines.size(), m_lines.size()};
        return {begin - m_lines.begin(), std::find_if(begin + 1, m_lines.end(), isHeader) - m_lines.begin()};
    }

    QList<qsizetype> linesOf(const QByteArray& key) const
    {
        QList<qsizetype> result;
        const auto [begin, end] = group();
        for (qsizetype i = begin; i < end; ++i) {
            if (keyOf(m_lines[i]) == key)
                result << i;
        }
        return result;
    }

    QByteArrayList m_lines;
};

struct Reading {
    EntryFile entry{{}};
    std::optional<QString> failure; // then nothing of it may be written back
};

// Nothing if there is no such file. One that cannot be read starts nothing.
std::optional<Reading> readingOf(const QString& path)
{
    QFile file(path);
    if (!file.exists())
        return {};
    if (!file.open(QIODevice::ReadOnly))
        return Reading{.failure = file.errorString()};
    const QByteArray bytes = file.read(largestFile + 1);
    if (file.error() != QFile::NoError)
        return Reading{.failure = file.errorString()};
    Reading result{.entry = EntryFile(bytes), .failure = {}};
    if (bytes.size() > largestFile)
        result.failure = qt_error_string(EFBIG);
    return result;
}

// An entry whose program is not there counts as missing.
std::optional<EntryFile> systemEntry(const QStringList& paths)
{
    for (const QString& path : paths) {
        if (const auto reading = readingOf(path))
            return reading->entry.isProgramThere() && reading->entry.hasCommand() ? std::optional(reading->entry) : std::nullopt;
    }
    return {};
}

void switchOn(EntryFile& entry)
{
    if (entry.value(hiddenKey))
        entry.set(hiddenKey, "false");
    if (entry.value(gnomeKey))
        entry.set(gnomeKey, "true");
}

std::optional<QString> write(const QString& path, const QByteArray& bytes)
{
    std::error_code error; // QDir gives no reason
    std::filesystem::create_directories(QFile::encodeName(QFileInfo(path).path()).toStdString(), error);
    if (error)
        return qt_error_string(error.value());
    QSaveFile file(path); // goes to the target of a link
    if (file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit())
        return {};
    return file.errorString();
}

} // namespace

Autostart::Autostart(QString userFolder, QStringList systemFolders)
{
    const QString name = QStringLiteral("/org.clip.Clip.desktop");
    m_userFile = userFolder + name;
    for (const QString& folder : systemFolders)
        m_systemFiles << folder + name;
}

Autostart Autostart::ofSession()
{
    const QString folder = QStringLiteral("/autostart");
    QStringList folders = QStandardPaths::standardLocations(QStandardPaths::GenericConfigLocation); // the user's one is the first
    for (QString& path : folders)
        path += folder;
    return Autostart(folders.first(), folders.mid(1));
}

Autostart::State Autostart::state() const
{
    const auto user = readingOf(m_userFile);
    const auto system = systemEntry(m_systemFiles);
    if (!system && (!user || !user->entry.hasCommand() || !user->entry.isProgramThere()))
        return State::Missing;
    return (user ? user->entry : *system).isOn() ? State::On : State::Off;
}

std::optional<QString> Autostart::set(bool on) const
{
    auto user = readingOf(m_userFile);
    if (user && user->failure)
        return user->failure;
    if (!on) {
        EntryFile entry = user ? user->entry : EntryFile({});
        entry.set(hiddenKey, "true");
        return write(m_userFile, entry.bytes());
    }

    auto system = systemEntry(m_systemFiles);
    const QString nothingThere = qt_error_string(ENOENT);
    if (!user || user->entry.onlyHides()) {
        if (!system)
            return nothingThere;
        if (!system->isOn()) { // the administrator's choice
            switchOn(*system);
            return write(m_userFile, system->bytes());
        }
        QFile file(m_userFile);
        return !user || file.remove() ? std::nullopt : std::optional(file.errorString());
    }

    EntryFile entry = user->entry;
    switchOn(entry);
    if (!entry.isOn()) { // its command is missing or not there
        if (!system)
            return nothingThere;
        if (!entry.hasCommand())
            entry.set(execKey, *system->value(execKey));
        if (!entry.isProgramThere())
            entry.remove(tryExecKey);
    }
    return write(m_userFile, entry.bytes());
}

} // namespace clip::app
