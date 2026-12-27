#pragma once

#include <QImage>
#include <QImageReader>
#include <QObject>
#include <QPointer>
#include <QSet>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>

class QThread;

namespace clip::app {

// Recognised by the first bytes, never by a name.
enum class PictureFormat { Unknown, Png, Jpeg, Bmp, Gif };
PictureFormat pictureFormatOf(const QByteArray& data);

struct PictureRequest {
    qint64 entry = 0;
    QByteArray data;
    QSize box; // in pixels of the screen; the picture is reduced to it, never enlarged
    bool isSelected = false; // goes before all others
};

// Gets the pixels, after everything that can be known without them was checked.
using Decode = std::function<QImage(QImageReader&)>;
QImage decodePicture(QImageReader& reader);

// How much memory the computer can still give, empty if unknown.
using FreeMemory = std::function<std::optional<qint64>()>;
std::optional<qint64> availableMemory();

// Clip's folder for what belongs to the session only.
QString runtimeFolder();

// Reads pictures from any source, one at a time, in a thread of its own. An empty file `decoding-<entry>` stands in the
// folder of marks meanwhile. One that is there at the start was left by a crash, and its entry is not decoded any more.
class PictureReader : public QObject {
    Q_OBJECT
public:
    // Null if the picture cannot be shown.
    using Callback = std::function<void(const QImage&)>;

    explicit PictureReader(const QString& markFolder, Decode decode = decodePicture, FreeMemory freeMemory = availableMemory,
                           int limitMs = 10'000);
    ~PictureReader() override; // breaks off what is being decoded

    // The answer comes in this object's thread, and not at all once the context is gone.
    void read(const PictureRequest& request, QObject* context, Callback callback);
    // What this context has asked for.
    void cancel(const QObject* context, qint64 entry);
    void cancelAll(const QObject* context);

    // For a new history, whose numbers begin again.
    void forgetCrashes();

private:
    enum class Stop { No, Later, ForGood };
    struct Job {
        PictureRequest request;
        QPointer<QObject> context; // these two are used in this object's thread only
        const QObject* asker = nullptr;
        Callback callback;
        std::atomic<Stop> stop = Stop::No;
    };
    class Source;

    void work();
    // Empty if it was stopped.
    std::optional<QImage> decode(Job& job);
    QImage decode(const PictureRequest& request, Source& source) const;
    QString markOf(qint64 entry) const;
    void cancelIf(const std::function<bool(const Job&)>& isMeant);

    const QString m_markFolder;
    const Decode m_decode;
    const FreeMemory m_freeMemory;
    const int m_limitMs;
    QSet<qint64> m_crashed;
    std::vector<std::shared_ptr<Job>> m_undelivered; // all of them, in this object's thread

    std::mutex m_mutex; // guards what follows
    std::condition_variable m_wake;
    std::deque<std::shared_ptr<Job>> m_selected;
    std::deque<std::shared_ptr<Job>> m_others;
    std::shared_ptr<Job> m_current;
    bool m_isEnding = false;

    std::unique_ptr<QThread> m_thread;
};

} // namespace clip::app
