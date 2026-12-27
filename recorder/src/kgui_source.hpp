#pragma once

#include "clipboard_source.hpp"

#include <QObject>

class KSystemClipboard;

namespace clip::recorder {

// The clipboard of KDE on Wayland and of X11.
class KguiSource : public QObject, public ClipboardSource {
    Q_OBJECT
public:
    explicit KguiSource(QObject* parent = nullptr);

    Offer offer() override;
    Content read(const QByteArray& name, qint64 maxBytes, QDeadlineTimer deadline) override;

private:
    bool hasChanged(); // since the last offer
    void deliver();

    KSystemClipboard* const m_clipboard;
    const bool m_isX11;
    int m_undelivered = 0;
    quint64 m_changes = 0;
    quint64 m_offered = 0; // m_changes at the last offer
};

} // namespace clip::recorder
