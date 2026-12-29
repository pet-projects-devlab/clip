#include "autostart.hpp"
#include "printing.hpp"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <cerrno>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

using State = Autostart::State;

const QByteArray entry = "[Desktop Entry]\nType=Application\nName=Clip\nExec=/usr/bin/clip --background\nNoDisplay=true\n";
const QByteArray hiddenEntry = "[Desktop Entry]\nType=Application\nName=Clip\nHidden=true\n";

class AutostartFolders {
public:
    QString user() const { return m_temporary.path() + "/user/autostart"; }
    QString system(int number = 1) const { return m_temporary.path() + "/system" + QString::number(number) + "/autostart"; }
    static QString in(const QString& folder) { return folder + "/org.clip.Clip.desktop"; }
    static void write(const QString& folder, const QByteArray& bytes)
    {
        REQUIRE(QDir().mkpath(folder));
        QFile file(in(folder));
        REQUIRE(file.open(QIODevice::WriteOnly));
        REQUIRE(file.write(bytes) == bytes.size());
    }
    QByteArray users() const { return bytesOf(in(user())); }
    bool hasUsers() const { return QFileInfo::exists(in(user())); }
    Autostart autostart() const { return Autostart(user(), {system(1), system(2)}); }

private:
    QTemporaryDir m_temporary;
};

} // namespace

TEST_CASE("Autostart is switched off and on")
{
    const AutostartFolders folders;
    folders.write(folders.system(2), entry);
    const Autostart autostart = folders.autostart();
    CHECK(autostart.state() == State::On);
    CHECK_FALSE(QFileInfo::exists(folders.user()));

    CHECK_FALSE(autostart.set(false));
    CHECK(autostart.state() == State::Off);
    CHECK(folders.users() == hiddenEntry);

    CHECK_FALSE(autostart.set(true));
    CHECK(autostart.state() == State::On);
    CHECK_FALSE(folders.hasUsers());
    CHECK(bytesOf(folders.in(folders.system(2))) == entry);

    // The administrator has switched it off, in the folder that comes first.
    for (const QByteArray key : {"Hidden=true", "X-GNOME-Autostart-enabled=false"}) {
        folders.write(folders.system(1), entry + key + "\n");
        CHECK(autostart.state() == State::Off);
        CHECK_FALSE(autostart.set(true));
        CHECK(autostart.state() == State::On);
        CHECK(folders.users() == entry + (key.startsWith("Hidden") ? "Hidden=false\n" : "X-GNOME-Autostart-enabled=true\n"));
        REQUIRE(QFile::remove(folders.in(folders.user())));
    }

    // Another program has just emptied the file.
    folders.write(folders.user(), "");
    CHECK_FALSE(autostart.set(false));
    CHECK(folders.users() == hiddenEntry);
}

TEST_CASE("Own autostart file is kept")
{
    struct Row {
        const char* name;
        QByteArray before, off, on;
    };
    const QByteArray start = "# mine\n[Desktop Entry]\nExec=/opt/clip --background\nX-Mine=1";
    const QByteArray other = "\n[Desktop Action a]\nHidden=true\nExec=x\n";
    const Row row = GENERATE_REF(values<Row>({
        {"no line that hides", start + "\n", start + "\nHidden=true\n", start + "\nHidden=false\n"},
        {"Windows line ends", "[Desktop Entry]\r\nExec=clip\r\nHidden=false\r\nX-Mine=1\r\n",
         "[Desktop Entry]\r\nExec=clip\r\nHidden=true\r\nX-Mine=1\r\n", "[Desktop Entry]\r\nExec=clip\r\nHidden=false\r\nX-Mine=1\r\n"},
        {"Windows line ends, line added", "[Desktop Entry]\r\nExec=clip\r\n", "[Desktop Entry]\r\nExec=clip\r\nHidden=true\r\n",
         "[Desktop Entry]\r\nExec=clip\r\nHidden=false\r\n"},
        {"no line end at the end", start, start + "\nHidden=true\n", start + "\nHidden=false\n"},
        {"no line end after the line that hides", start + "\nHidden=false", start + "\nHidden=true", start + "\nHidden=false"},
        {"second group", start + "\n" + other, start + "\nHidden=true\n" + other, start + "\nHidden=false\n" + other},
        {"spaces", start + "\nHidden = false\n", start + "\nHidden=true\n", start + "\nHidden=false\n"},
    }));
    CAPTURE(row.name);
    const bool isLink = GENERATE(false, true);
    CAPTURE(isLink);
    const AutostartFolders folders;
    folders.write(folders.system(), entry);
    const QString target = folders.system(3);
    folders.write(isLink ? target : folders.user(), row.before);
    if (isLink) {
        REQUIRE(QDir().mkpath(folders.user()));
        REQUIRE(QFile::link(folders.in(target), folders.in(folders.user())));
    }
    const Autostart autostart = folders.autostart();
    CHECK(autostart.state() == State::On);

    CHECK_FALSE(autostart.set(false));
    CHECK(autostart.state() == State::Off);
    CHECK(folders.users() == row.off);

    CHECK_FALSE(autostart.set(true));
    CHECK(autostart.state() == State::On);
    CHECK(folders.users() == row.on);
    CHECK(QFileInfo(folders.in(folders.user())).isSymLink() == isLink);
}

TEST_CASE("Autostart changed outside Clip")
{
    const AutostartFolders folders;
    folders.write(folders.system(), entry);
    const Autostart autostart = folders.autostart();
    struct Row {
        QByteArray users;
        std::optional<QByteArray> on; // nothing: no file
    };
    const Row row = GENERATE(values<Row>({
        {hiddenEntry, {}},
        {"[Desktop Entry]\nHidden = true\n", {}},
        {hiddenEntry + "X-GNOME-Autostart-enabled=false\n", {}},
        {entry + "Hidden=true\n", entry + "Hidden=false\n"},
        {entry + "Hidden = true\n", entry + "Hidden=false\n"},
        {entry + "X-GNOME-Autostart-enabled=false\n", entry + "X-GNOME-Autostart-enabled=true\n"},
        {entry + "Hidden=true\nX-GNOME-Autostart-enabled=false\n", entry + "Hidden=false\nX-GNOME-Autostart-enabled=true\n"},
        // Without a command nothing is started.
        {"[Desktop Entry]\nX-Mine=1\n", "[Desktop Entry]\nX-Mine=1\nExec=/usr/bin/clip --background\n"},
        {"[Desktop Entry]\nExec=\n", "[Desktop Entry]\nExec=/usr/bin/clip --background\n"},
        {"# mine", "# mine\n" + entry.first(entry.indexOf("NoDisplay"))},
        {"", {}},
        // Nor with one that is said not to be there.
        {entry + "TryExec=/nowhere/clip\n", entry},
    }));
    CAPTURE(row.users);
    CHECK(autostart.state() == State::On);
    folders.write(folders.user(), row.users);
    CHECK(autostart.state() == State::Off);

    CHECK_FALSE(autostart.set(true));

    CHECK(autostart.state() == State::On);
    CHECK(folders.hasUsers() == row.on.has_value());
    if (row.on)
        CHECK(folders.users() == *row.on);
}

TEST_CASE("Clip without an autostart entry")
{
    const AutostartFolders folders;
    const Autostart autostart = folders.autostart();
    CHECK(autostart.state() == State::Missing);
    CHECK(autostart.set(true));
    CHECK_FALSE(folders.hasUsers());

    folders.write(folders.user(), hiddenEntry);
    CHECK(autostart.state() == State::Missing);
    CHECK(autostart.set(true));
    CHECK(folders.users() == hiddenEntry);

    folders.write(folders.user(), entry);
    CHECK(autostart.state() == State::On);
    CHECK_FALSE(autostart.set(false));
    CHECK(autostart.state() == State::Off);
    CHECK_FALSE(autostart.set(true));
    CHECK(autostart.state() == State::On);
    CHECK(folders.users() == entry + "Hidden=false\n");
    REQUIRE(QFile::remove(folders.in(folders.user())));

    for (const auto& [program, state] : {std::pair("/nowhere/clip", State::Missing), std::pair("no-such-program", State::Missing),
                                         std::pair("/bin/sh", State::On), std::pair("sh", State::On), std::pair("", State::On)}) {
        CAPTURE(program);
        folders.write(folders.system(), entry + "TryExec=" + program + "\n");
        CHECK(autostart.state() == state);
    }
}

TEST_CASE("Autostart cannot be written")
{
    const AutostartFolders folders;
    folders.write(folders.system(), entry);
    const Autostart autostart = folders.autostart();
    const QString parent = QFileInfo(folders.user()).path();
    REQUIRE(QDir().mkpath(parent));
    setMode(parent, 0500);
    CHECK(autostart.set(false) == qt_error_string(EACCES));
    setMode(parent, 0700);

    REQUIRE(QDir().mkpath(folders.user()));
    setMode(folders.user(), 0500);
    CHECK_FALSE(autostart.set(false).value_or(QString()).isEmpty());
    CHECK(autostart.state() == State::On);
    setMode(folders.user(), 0700);

    folders.write(folders.user(), hiddenEntry);
    setMode(folders.user(), 0500);
    CHECK_FALSE(autostart.set(true).value_or(QString()).isEmpty());
    CHECK(autostart.state() == State::Off);
    setMode(folders.user(), 0700);

    const QByteArray large = entry + "#" + QByteArray(64 * 1'024, 'x') + "\n";
    folders.write(folders.user(), large);
    CHECK_FALSE(autostart.set(false).value_or(QString()).isEmpty());
    CHECK(folders.users() == large);
}

TEST_CASE("Autostart folders of the session")
{
    const AutostartFolders folders;
    const auto parent = [](const QString& folder) { return QFileInfo(folder).path(); };
    const QByteArray home = qgetenv("XDG_CONFIG_HOME"), dirs = qgetenv("XDG_CONFIG_DIRS");
    const bool hadHome = qEnvironmentVariableIsSet("XDG_CONFIG_HOME"), hadDirs = qEnvironmentVariableIsSet("XDG_CONFIG_DIRS");
    qputenv("XDG_CONFIG_HOME", parent(folders.user()).toUtf8());
    qputenv("XDG_CONFIG_DIRS", (parent(folders.system(1)) + ":" + parent(folders.system(2))).toUtf8());
    folders.write(folders.system(2), entry);
    CHECK(Autostart::ofSession().state() == State::On);
    folders.write(folders.system(1), entry + "Hidden=true\n");
    CHECK(Autostart::ofSession().state() == State::Off);
    CHECK_FALSE(Autostart::ofSession().set(true));
    CHECK(folders.hasUsers());
    hadHome ? qputenv("XDG_CONFIG_HOME", home) : qunsetenv("XDG_CONFIG_HOME");
    hadDirs ? qputenv("XDG_CONFIG_DIRS", dirs) : qunsetenv("XDG_CONFIG_DIRS");
}
