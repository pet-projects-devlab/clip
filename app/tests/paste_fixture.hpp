#pragma once

#include "desktop_fixture.hpp"

#include <QCryptographicHash>
#include <QDir>

#include <algorithm>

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

} // namespace clip::test
