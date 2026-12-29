#pragma once

#include "desktop_fixture.hpp"
#include "played_gnome.hpp"
#include "target_output.hpp"

#include <QDir>
#include <QSettings>
#include <QTemporaryDir>

#include <cstdio>

namespace clip::test {

// clip-target: a program on the desktop of the test that takes pastes and tells what happens to its window.
class PasteTarget : public OtherProgram, public TargetOutput {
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

private:
    QByteArray newOutput() override { return output(); }

    Desktop& m_desktop;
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
        QSettings(path(), QSettings::IniFormat).setValue(key, value);
    }
    QByteArray bytes() const
    {
        QFile file(path());
        REQUIRE(file.open(QIODevice::ReadOnly));
        return file.readAll();
    }
    QStringList environment() const { return {"XDG_CONFIG_HOME=" + m_folder.path()}; }

private:
    QString path() const { return m_folder.filePath("clip/clip.conf"); }
    QTemporaryDir m_folder;
};

} // namespace clip::test
