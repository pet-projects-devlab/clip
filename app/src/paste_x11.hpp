#pragma once

#include "paste.hpp"
#include "paste_kwin.hpp"

#include <QAbstractNativeEventFilter>

struct xcb_connection_t;

namespace clip::app {

// Pastes on X11, through the window manager and the extension for tests, which every X server has.
class PasteX11 : public KeyPasteDesktop, private QAbstractNativeEventFilter {
    Q_OBJECT
public:
    explicit PasteX11(PasteKWin::Entries entries);
    ~PasteX11() override;

    Access access() const override;
    std::optional<Target> active() const override;
    void askActive(std::function<void(std::optional<Target>)> answer) override;
    std::optional<Target> lastUsed() const override;
    void activate(const Target& target) override;
    void askReleased(std::function<void(bool)> answer) override;
    void askTaken(PasteKeys keys, std::function<void(bool)> answer) override;
    void programsKnown() override;
    // The X server keeps the keys of a program that has crashed down. Only the one running Clip may do this.
    void releaseLeftKeys() override;

    // While a request for the clipboard is being answered: whether it is one of the target's.
    void findReader(const std::function<void(ReaderIs)>& answer);

protected:
    void check(const Target& target, const QSet<PasteKey>& own, std::function<void(Check)> answer) override;
    void press(PasteKey key) override;
    void release(PasteKey key) override;

private slots:
    void lockChanged(bool isLocked) { m_isLocked = isLocked; }

private:
    bool nativeEventFilter(const QByteArray& type, void* message, qintptr* result) override;
    std::optional<Target> targetOf(quint32 window) const;
    void askActive(int triesLeft, const std::function<void(std::optional<Target>)>& answer);
    void noteLastUsed();
    void setKey(PasteKey key, bool isDown);

    const PasteKWin::Entries m_entries;
    xcb_connection_t* const m_x;
    quint32 m_root = 0;
    quint32 m_activeWindow = 0; // the numbers of names
    quint32 m_clipboard = 0;
    quint32 m_lastUsed = 0;
    QList<quint32> m_unjudged; // active before the programs were known, the last one at the end
    quint32 m_requestor = 0; // of the request that Qt handles now
    Target m_target;         // of the last keys
    bool m_isLocked = false;
    int m_down = 0; // keys of Clip
};

} // namespace clip::app
