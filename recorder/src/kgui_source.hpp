#pragma once

#include "clipboard_source.hpp"
#include "kwin_programs.hpp"
#include "x11_mark.hpp"
#include "x11_program.hpp"

#include <QObject>
#include <QPointer>

#include <memory>

class KSystemClipboard;
class QMimeData;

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
    void readingBegins() override;
    void readingEnds() override;
    void catchUp() override;
    static bool fitsQt(); // else Clip was built for another version of it
    bool canName() const override { return m_isX11 || (m_programs && m_programs->isWorking()); }

private:
    class OwnerWatch;
    class ReadingTimes;

    bool isEmpty() const; // at the change that is handled now
    bool hasChanged();    // since the last offer
    void deliver();

    KSystemClipboard* const m_clipboard;
    const bool m_isX11;
    std::unique_ptr<OwnerWatch> m_ownerWatch; // on X11
    std::unique_ptr<X11Programs> m_x11Programs; // on X11
    X11Programs::Windows m_x11Windows; // of the last undelivered change
    uint32_t m_x11ChangedAt = 0; // the first undelivered change, by the time of the X server
    std::unique_ptr<X11Mark> m_x11Mark; // on Wayland
    bool m_isMarkedOnX11 = false; // the last offer
    std::unique_ptr<ReadingTimes> m_readingTimes; // on Wayland
    std::unique_ptr<KWinPrograms> m_programs; // on Wayland
    ActivePrograms::Time m_from; // the first undelivered change was made then or later
    int m_undelivered = 0;
    quint64 m_changes = 0;
    quint64 m_offered = 0; // m_changes at the last offer
    QPointer<const QMimeData> m_offeredData; // on Wayland, where every content has an object of its own
    quint64 m_x11Copies = 0; // of X11 programs, when the content was offered
    quint64 m_x11Repeats = 0; // by KWin, then
    std::optional<quint64> m_x11Change; // m_changes at the last copy of an X11 program
};

} // namespace clip::recorder
