#pragma once

#include "clipboard_source.hpp"
#include "x11_mark.hpp"

#include <QObject>

#include <memory>

class KSystemClipboard;

namespace clip::recorder {

// The clipboard of KDE on Wayland and of X11.
class KguiSource : public QObject, public ClipboardSource {
    Q_OBJECT
public:
    explicit KguiSource(QObject* parent = nullptr);
    ~KguiSource() override;

    // Whether this session has a clipboard that a program without the keyboard focus can watch.
    static bool isSupported();

    Offer offer() override;
    Content read(const QByteArray& name, qint64 maxBytes, QDeadlineTimer deadline) override;

private:
    class OwnerWatch;

    bool isEmpty() const; // at the change that is handled now
    bool hasChanged();    // since the last offer
    void deliver();

    KSystemClipboard* const m_clipboard;
    const bool m_isX11;
    std::unique_ptr<OwnerWatch> m_ownerWatch; // on X11
    std::unique_ptr<X11Mark> m_x11Mark; // on Wayland
    bool m_isMarkedOnX11 = false; // the last offer
    int m_undelivered = 0;
    quint64 m_changes = 0;
    quint64 m_offered = 0; // m_changes at the last offer
    std::optional<quint64> m_x11Change; // m_changes at the last copy of an X11 program
};

} // namespace clip::recorder
