#pragma once

#include "entry_copy.hpp"
#include "notification.hpp"
#include "paste.hpp"

#include <QMimeData>
#include <QPointer>

namespace clip::app {

// Pastes what is on the clipboard now without its formatting, from any program and without a window. Only if it is
// certain that this content is an entry of the history; an older one is never taken instead.
class PlainPaste : public QObject {
    Q_OBJECT
public:
    PlainPaste(HistoryService& service, Recording& recording, PasteDesktop& desktop, Paste& paste, const Wording& wording,
               const Desktop& clipboard = {});

    void start();
    bool isAtWork() const { return m_isAtWork && !isOver(m_run); } // until the text is on the clipboard

private:
    bool isOver(quint64 run) const { return run != m_paste.run(); } // the user has chosen something else since
    void begin(const std::optional<Target>& target);
    void look();
    void found(std::optional<qint64> id);
    void copied(bool isThere);
    void refuse(const QString& words);
    void finished(Outcome outcome);

    HistoryService& m_service;
    Recording& m_recording;
    PasteDesktop& m_desktop;
    Paste& m_paste;
    const Wording m_wording;
    const Desktop m_clipboard;
    CopyNotification m_notification;

    quint64 m_run = 0;          // of the paste, also when nothing can be pasted
    bool m_isPasting = false;   // else the text is only copied
    bool m_isCopied = false;
    bool m_isAtWork = false;
    bool m_isLastNotTaken = false;
    QString m_words;            // what to say when it is only copied
    QDeadlineTimer m_end;
    std::optional<Entry> m_entry; // that was on the clipboard when it was looked at last
    QPointer<const QMimeData> m_offered; // its text
    QPointer<const QMimeData> m_outdated; // offered by Clip before the history was replaced, so its number means nothing
};

} // namespace clip::app
