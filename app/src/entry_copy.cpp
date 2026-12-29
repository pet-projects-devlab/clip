#include "entry_copy.hpp"
#include "clipboard.hpp"
#include "offered_entry.hpp"

#include <QClipboard>
#include <QGuiApplication>
#include <QMimeData>

#include <wayland-client.h>

namespace clip::app {

namespace {

// Lives until the desktop has answered, so nothing here has to know whether Qt still has the same connection.
struct Question {
    std::function<void()> answered;

    static void done(void* data, wl_callback* callback, uint32_t)
    {
        const std::unique_ptr<Question> question(static_cast<Question*>(data));
        wl_callback_destroy(callback);
        question->answered();
    }
};
constexpr wl_callback_listener questionListener{Question::done};

} // namespace

void confirmCopy(QObject* context, const Desktop& desktop, const std::function<void(bool)>& callback)
{
    auto* limit = new QTimer(context);
    limit->setSingleShot(true);
    const auto finish = [limit = QPointer(limit), callback](bool isThere) {
        if (!limit || !limit->parent())
            return;
        limit->setParent(nullptr); // it has been told
        limit->deleteLater();
        callback(isThere);
    };
    QObject::connect(limit, &QTimer::timeout, limit, [finish] { finish(false); });
    limit->start(desktop.limitMs);
    if (!desktop.ask([finish] { finish(OfferedEntry::current() != nullptr); }))
        finish(false);
}

bool askDesktop(std::function<void()> answered)
{
    if (!QGuiApplication::platformName().startsWith(u"wayland")) {
        answered(); // on X11 Qt has asked already who owns the clipboard
        return true;
    }
    // None if Clip was built with another version of Qt.
    const auto* wayland = qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>();
    wl_display* display = wayland ? wayland->display() : nullptr;
    wl_callback* callback = display ? wl_display_sync(display) : nullptr;
    if (!callback)
        return false;
    wl_callback_add_listener(callback, &questionListener, new Question{std::move(answered)});
    wl_display_flush(display);
    return true;
}

void copyEntry(HistoryService& service, qint64 id, Form form, QObject* context, std::function<void(const CopyOutcome&)> callback,
               const Desktop& desktop)
{
    service.copySource(id, context, [=, callback = std::move(callback)](const Result<Entry>& read) {
        if (!read) {
            callback({CopyOutcome::Result::NotRead, read.error(), {}});
            return;
        }
        const EntrySummary& entry = read.value().summary;
        const bool isText = entry.type == EntryType::Text || entry.type == EntryType::Link;
        const bool isPlain = isText && form != Form::Whole;
        auto data = isPlain ? plainClipboardDataOf(read.value()) : clipboardDataOf(read.value());
        if (!data && form == Form::PlainIfPossible)
            data = clipboardDataOf(read.value());
        if (!data) {
            callback({CopyOutcome::Result::NoPlainText, {}, entry});
            return;
        }
        QGuiApplication::clipboard()->setMimeData(data.release());
        confirmCopy(context, desktop, [callback, entry](bool isThere) {
            callback({isThere ? CopyOutcome::Result::Copied : CopyOutcome::Result::Refused, {}, entry});
        });
    });
}

QString copyFailure(const CopyOutcome& outcome, const Wording& wording)
{
    switch (outcome.result) {
    case CopyOutcome::Result::NoPlainText: return wording(text::noPlainText);
    case CopyOutcome::Result::Refused: return wording(text::copyFailed, wording(text::reasonRefused));
    case CopyOutcome::Result::NotRead: return wording(text::copyFailed, wording(reasonOf(outcome.error)));
    case CopyOutcome::Result::Copied: break;
    }
    return {};
}

} // namespace clip::app
