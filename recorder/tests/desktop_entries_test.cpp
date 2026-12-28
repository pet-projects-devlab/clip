#include "desktop_entries.hpp"
#include "history_fixture.hpp" // readable values

#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include <algorithm>
#include <chrono>
#include <thread>

using namespace clip;
using namespace clip::recorder;

namespace {

// The folders of the user and of the system, in the order in which they count.
class Applications {
public:
    Applications()
    {
        for (const QString& folder : folders())
            REQUIRE(QDir().mkpath(folder));
    }
    QStringList folders() const { return {m_folder.filePath("user"), m_folder.filePath("system")}; }
    void write(const QString& name, const QByteArray& lines) const
    {
        const QString path = m_folder.filePath(name);
        REQUIRE(QDir().mkpath(QFileInfo(path).path()));
        QFile file(path);
        REQUIRE(file.open(QIODevice::WriteOnly));
        file.write(lines);
    }
    void add(const QString& name, const QByteArray& lines) const { write(name, "[Desktop Entry]\nType=Application\n" + lines); }
    void remove(const QString& name) const { REQUIRE(QDir(m_folder.filePath(name)).removeRecursively()); }
    DesktopEntries read(const QStringList& languages = {"ru-RU", "ru"}) const { return DesktopEntries::read(folders(), languages); }

private:
    QTemporaryDir m_folder;
};

std::optional<Program> found(const DesktopEntries& entries, const QString& desktopFile, const QString& windowClass)
{
    return entries.programFor(desktopFile, windowClass);
}

} // namespace

TEST_CASE("Name from the desktop entry")
{
    const Applications applications;
    applications.add("system/org.kde.kate.desktop", "Name=Kate\nName[ru]=Кейт\nName[ru_RU]=Кейт по-русски\nIcon=kate\n");
    applications.add("system/firefox-esr.desktop", "Name=Firefox\nName[de]=Feuerfuchs\nName[ru]=Файрфокс\n");
    applications.add("system/debian-xterm.desktop", "Name=XTerm\nStartupWMClass=XTerm\n");
    applications.add("system/kde/tool.desktop", "Name=Tool\n");
    // The same class: a visible entry goes first, then the order of the ids.
    applications.add("system/a-helper.desktop", "Name=Helper\nNoDisplay=true\nStartupWMClass=Shared\n");
    applications.add("system/c-main.desktop", "Name=Third\nStartupWMClass=Shared\n");
    applications.add("system/b-main.desktop", "Name=Second\nStartupWMClass=Shared\n");
    applications.add("system/com.bitwarden.desktop.desktop", "Name=Bitwarden\n");
    const DesktopEntries entries = applications.read();

    struct Case { QString desktopFile, windowClass; Program program; };
    for (const Case& c : {Case{"org.kde.kate", "kate", {"org.kde.kate", "Кейт по-русски"}},
                          Case{"Firefox-ESR", "", {"firefox-esr", "Файрфокс"}},
                          Case{"", "Firefox-Esr", {"firefox-esr", "Файрфокс"}},
                          Case{"", "xterm", {"debian-xterm", "XTerm"}},
                          Case{"unknown", "XTerm", {"debian-xterm", "XTerm"}},
                          Case{"com.bitwarden.desktop", "Electron", {"com.bitwarden.desktop", "Bitwarden"}}, // the ending is a part of the id
                          Case{"Com.Bitwarden.desktop", "", {"com.bitwarden.desktop", "Bitwarden"}},
                          Case{"com.bitwarden.desktop.desktop", "", {"com.bitwarden.desktop", "Bitwarden"}},
                          Case{"", "shared", {"b-main", "Second"}},
                          Case{"kde-tool", "", {"kde-tool", "Tool"}},
                          Case{"/usr/share/applications/org.kde.kate.desktop", "", {"org.kde.kate", "Кейт по-русски"}},
                          Case{"org.kde.kate.desktop", "", {"org.kde.kate", "Кейт по-русски"}},
                          Case{"", "Unheard Of", {"Unheard Of", "Unheard Of"}},
                          Case{"only.an.id", "", {"only.an.id", "only.an.id"}}}) {
        INFO(c.desktopFile.toStdString() << " / " << c.windowClass.toStdString());
        CHECK(found(entries, c.desktopFile, c.windowClass) == c.program);
    }
    CHECK_FALSE(found(entries, "", ""));
    CHECK_FALSE(found(entries, "", QString(300, u'\n'))); // nothing is left of it
    // Only the first language counts, else its general name.
    CHECK(found(applications.read({"en-US", "ru-RU"}), "org.kde.kate", "") == Program{"org.kde.kate", "Kate"});
    CHECK(found(applications.read({"de"}), "firefox-esr", "") == Program{"firefox-esr", "Feuerfuchs"});
    CHECK(entries.find("org.kde.kate", "")->icon == u"kate");
    CHECK(entries.find("a-helper", "")->isHidden);
}

TEST_CASE("Categories of a desktop entry")
{
    const Applications applications;
    applications.add("system/terminal.desktop", "Name=T\nCategories=Qt; System;TerminalEmulator;;\n");
    applications.add("system/none.desktop", "Name=N\n");
    const DesktopEntries entries = applications.read();
    CHECK(entries.find("terminal", "")->categories == QStringList{"Qt", "System", "TerminalEmulator"});
    CHECK(entries.find("none", "")->categories.isEmpty());
}

TEST_CASE("Odd desktop entries")
{
    const Applications applications;
    applications.add("system/deleted.desktop", "Name=Deleted\n");
    applications.add("user/deleted.desktop", "Name=Deleted\nHidden=true\n");
    applications.add("system/long.desktop", "Name=" + QByteArray("long\\nname\\t").repeated(60) + "\n");
    applications.add("system/nameless.desktop", "Icon=x\n");
    applications.add("system/both.desktop", "Name=Of the system\n");
    applications.add("user/both.desktop", "Name=Of the user\\sbeside\\\\it\n");
    applications.write("system/none.desktop", QByteArray::fromHex("00ff10") + "Name=x");
    applications.write("system/link.desktop", "[Desktop Entry]\nType=Link\nName=Link\n");
    applications.write("system/notes.txt", "[Desktop Entry]\nType=Application\nName=Notes\n");
    applications.add("system/action.desktop", "Name = Main \n# Name=Comment\n[Desktop Action new]\nName=New window\n");
    applications.add("system/huge.desktop", "Name=Huge\n#" + QByteArray(256 * 1024, 'x'));
    REQUIRE(QFile::link("/nowhere", applications.folders().last() + "/dangling.desktop"));
    REQUIRE(QFile::link(applications.folders().last(), applications.folders().last() + "/circle"));
    const DesktopEntries entries = applications.read();

    CHECK_FALSE(entries.find("deleted", ""));
    CHECK(found(entries, "deleted", "") == Program{"deleted", "deleted"}); // like one that nothing is known of
    const QString name = found(entries, "long", "")->name;
    CHECK(name.size() == 100);
    CHECK(name.startsWith(u"long name long name"));
    CHECK(std::ranges::none_of(name, [](QChar letter) { return letter.category() == QChar::Other_Control; }));
    CHECK(found(entries, "nameless", "") == Program{"nameless", "nameless"});
    CHECK(found(entries, "both", "")->name == u"Of the user beside\\it");
    CHECK(found(entries, "action", "")->name == u"Main");
    for (const char* wrong : {"none", "link", "notes", "huge", "dangling"})
        CHECK_FALSE(entries.find(wrong, ""));
}

TEST_CASE("Desktop entries that change")
{
    const Applications applications;
    applications.add("system/a.desktop", "Name=A\n");
    applications.add("system/kde/b.desktop", "Name=B\n");
    DesktopEntries entries = applications.read();
    CHECK(entries.all().size() == 2);
    CHECK_FALSE(entries.isOutdated());
    std::this_thread::sleep_for(std::chrono::milliseconds(20)); // file systems note times in steps of some milliseconds
    applications.add("system/kde/c.desktop", "Name=C\n");
    CHECK(entries.isOutdated());
    entries = applications.read();
    CHECK(entries.find("kde-c", ""));
    CHECK_FALSE(entries.isOutdated());
    applications.remove("system/kde");
    CHECK(entries.isOutdated());
    applications.remove("system");
    CHECK(entries.isOutdated());
    entries = applications.read();
    CHECK(entries.all().isEmpty());
    CHECK_FALSE(entries.isOutdated());
    CHECK(QDir().mkpath(applications.folders().last()));
    CHECK(entries.isOutdated()); // a folder that was not there
    CHECK_FALSE(DesktopEntries().isOutdated()); // of no folder at all
}

TEST_CASE("Thousand desktop entries are read quickly")
{
    const Applications applications;
    for (int i = 0; i < 1'000; ++i) {
        const QByteArray number = QByteArray::number(i);
        applications.add("system/app" + number + ".desktop",
                         "Name=App " + number + "\nIcon=app\n" + QByteArray("Name[xx]=Something in another language\n").repeated(100));
    }
    QElapsedTimer clock;
    clock.start();
    const DesktopEntries entries = applications.read();
    const qint64 needed = clock.elapsed();
    CHECK(entries.all().size() == 1'000);
#ifdef NDEBUG
    CHECK(needed < 500);
#endif
    WARN("1,000 desktop entries read in " << needed << " ms");
}
