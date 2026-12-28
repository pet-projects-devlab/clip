#pragma once

#include "desktop_fixture.hpp"
#include "played_gnome.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QSettings>
#include <QTemporaryDir>

#include <algorithm>
#include <cstdio>

namespace clip::test {

// clip-target: a program on the desktop of the test that takes pastes and tells what happens to its window.
class PasteTarget : public OtherProgram {
public:
    enum Kind { OfDesktop, X11InKWin };

    explicit PasteTarget(Desktop& desktop, const QStringList& options = {}, Kind kind = OfDesktop)
        : OtherProgram((kind == X11InKWin ? desktop.kwin->useX11() : void(), QStringLiteral(CLIP_TARGET)), options), m_desktop(desktop)
    {
        if (kind == X11InKWin)
            desktop.kwin->useWayland();
        if (options.contains("--greedy")) {
            REQUIRE(eventually([&] { return lines().contains("ready"); }, 10'000));
            return;
        }
        (void)eventually([&] { return isActive(); }, 1'000);
        if (!isActive())
            activate();
        REQUIRE(becomesActive());
    }

    void activate(const QByteArray& title = {}) { m_desktop.activate(pid(), title); }
    bool isActive()
    {
        const QByteArrayList said = lines();
        return said.lastIndexOf("active") > said.lastIndexOf("inactive");
    }
    [[nodiscard]] bool becomesActive(bool active = true)
    {
        return eventually([&] { return isActive() == active; }, 10'000);
    }

    // What it has read: "<format> <size> <hash>".
    QByteArrayList pasted() { return after("pasted "); }
    // Whether it has read exactly this so often.
    int count(const QByteArray& content)
    {
        const QByteArray end = ' ' + QByteArray::number(content.size()) + ' ' + QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex();
        return static_cast<int>(std::ranges::count_if(lines(), [&](const QByteArray& line) { return line.endsWith(end); }));
    }
    [[nodiscard]] bool gets(const QByteArray& content, int ms = 5'000)
    {
        return eventually([&] { return count(content) > 0; }, ms);
    }
    // "down 37" and so on, with the numbers of X11: 37 is the left Ctrl key, 62 the right Shift key, 55 V, 118 Insert.
    QByteArrayList keys()
    {
        QByteArrayList result;
        for (const QByteArray& line : lines()) {
            if (line.startsWith("down ") || line.startsWith("up "))
                result << line;
        }
        return result;
    }
    void forget() { (void)lines(), m_said = isActive() ? "active\n" : "inactive\n"; }

    QByteArrayList lines()
    {
        m_said += output();
        QByteArrayList result = m_said.split('\n');
        result.removeLast(); // behind the last end of a line may be a half one
        return result;
    }

private:
    QByteArrayList after(const QByteArray& start)
    {
        QByteArrayList result;
        for (const QByteArray& line : lines()) {
            if (line.startsWith(start))
                result << line.sliced(start.size());
        }
        return result;
    }

    Desktop& m_desktop;
    QByteArray m_said;
};

// The real Clip and recorder in Russian, and what they tell the user.
class PastingClip {
public:
    // `times` as in CLIP_TEST_TIMES, `more` as in QuickClip.
    PastingClip(Desktop& desktop, const QStringList& texts, const QString& times = {}, const QStringList& more = {})
        : m_desktop(desktop), clip(desktop, texts, QStringList{"LANG=ru_RU.UTF-8", "CLIP_TEST_TIMES=login=1,log=1" + (times.isEmpty() ? QString() : "," + times)} + more)
    {
    }
    ~PastingClip() { std::fprintf(stderr, "%s", errors().constData()); } // shown when the test fails
    // Opens the small window over this program and presses these keys there.
    void choose(PasteTarget& target, const QStringList& keys = {"enter"})
    {
        clip.command();
        REQUIRE(target.becomesActive(false));
        m_desktop.press(keys);
    }
    QStringList told() const
    {
        QStringList result;
        for (const PlayedNotifications::Told& one : notifications.told)
            result << one.title;
        return result;
    }
    [[nodiscard]] bool tells(const QString& words)
    {
        return eventually([&] { return told() == QStringList{words}; });
    }
    QByteArray errors() const { return clip.errors(); }

private:
    Desktop& m_desktop;

public:
    PlayedNotifications notifications;
    QuickClip clip;
};

// A folder for XDG_CONFIG_HOME with these settings.
class WrittenSettings {
public:
    WrittenSettings(const QString& key, const QString& value)
    {
        QSettings(m_folder.filePath("clip/clip.conf"), QSettings::IniFormat).setValue(key, value);
    }
    QStringList environment() const { return {"XDG_CONFIG_HOME=" + m_folder.path()}; }

private:
    QTemporaryDir m_folder;
};

} // namespace clip::test
