#pragma once

#include "paste_rules.hpp"
#include "plasma_windows.hpp"

namespace clip::app {

quint32 codeOf(PasteKey key); // its number in evdev
// Whether these keys are a global shortcut of Plasma, also of Plasma on X11. The answer comes later.
void askGlobalShortcut(PasteKeys keys, QObject* context, std::function<void(bool)> answer);

// Pastes on KDE Wayland, through KWin's own interfaces for windows and keys.
class PasteKWin : public KeyPasteDesktop {
    Q_OBJECT
public:
    // The installed programs; null as long as they are not known, and then nothing is pasted.
    using Entries = std::function<const recorder::DesktopEntries*()>;

    PasteKWin(PlasmaWindows& windows, Entries entries);
    ~PasteKWin() override;

    Access access() const override;
    std::optional<Target> active() const override;
    void askActive(std::function<void(std::optional<Target>)> answer) override;
    std::optional<Target> lastUsed() const override;
    void activate(const Target& target) override;
    void askReleased(std::function<void(bool)> answer) override;
    void askTaken(PasteKeys keys, std::function<void(bool)> answer) override;
    void programsKnown() override;

protected:
    void check(const Target& target, const QSet<PasteKey>& own, std::function<void(Check)> answer) override;
    void press(PasteKey key) override;
    void release(PasteKey key) override;

private:
    std::optional<Target> targetOf(const PlasmaWindows::Window& window) const;
    void noteLastUsed();

    PlasmaWindows& m_windows;
    const Entries m_entries;
    QByteArray m_lastUsed;
    QList<QByteArray> m_unjudged; // active before the programs were known, the last one at the end
};

} // namespace clip::app
