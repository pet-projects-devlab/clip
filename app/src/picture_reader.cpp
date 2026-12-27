#include "picture_reader.hpp"

#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QThread>
#include <QtEndian>

#include <algorithm>
#include <cstring>
#include <fcntl.h>
#include <new>
#include <unistd.h>

namespace clip::app {

namespace {

constexpr qint64 mostPixels = 64'000'000;
constexpr qint64 mostBytes = 512'000'000;
constexpr qint64 reserve = 64'000'000;
const QString markName = QStringLiteral("decoding-");

const char* nameOf(PictureFormat format)
{
    switch (format) {
    case PictureFormat::Png: return "png";
    case PictureFormat::Jpeg: return "jpeg";
    case PictureFormat::Bmp: return "bmp";
    case PictureFormat::Gif: return "gif";
    case PictureFormat::Unknown: break;
    }
    return nullptr;
}

// Entry numbers of the marks in a folder.
QList<qint64> marksIn(const QString& folder)
{
    QList<qint64> entries;
    for (const QString& name : QDir(folder).entryList({markName + u'*'}, QDir::Files | QDir::Hidden)) {
        bool isNumber = false;
        const qint64 entry = name.sliced(markName.size()).toLongLong(&isNumber);
        if (isNumber && entry > 0 && name == markName + QString::number(entry))
            entries << entry;
    }
    return entries;
}

// A PNG without its texts. The decoder would unpack all of them before it tells the size of the picture, and a small file
// can hold gigabytes of them.
QByteArray withoutTexts(const QByteArray& data)
{
    constexpr qsizetype signature = 8, frame = 12; // length, name and checksum of a part
    QByteArray kept;
    qsizetype copied = 0, begin = signature;
    while (data.size() - begin >= frame) {
        const qsizetype size = frame + qFromBigEndian<quint32>(data.constData() + begin);
        if (size > data.size() - begin)
            break; // damaged; the decoder comes to the same end
        const QByteArrayView name = QByteArrayView(data).sliced(begin + 4, 4);
        if (name == "tEXt" || name == "zTXt" || name == "iTXt") {
            kept += QByteArrayView(data).sliced(copied, begin - copied);
            copied = begin + size;
        }
        begin += size;
    }
    if (copied == 0)
        return data;
    return kept + data.sliced(copied);
}

} // namespace

PictureFormat pictureFormatOf(const QByteArray& data)
{
    if (data.startsWith("\x89PNG\r\n\x1a\n"))
        return PictureFormat::Png;
    if (data.startsWith("\xff\xd8\xff"))
        return PictureFormat::Jpeg;
    if (data.startsWith("BM"))
        return PictureFormat::Bmp;
    if (data.startsWith("GIF87a") || data.startsWith("GIF89a"))
        return PictureFormat::Gif;
    return PictureFormat::Unknown;
}

QImage decodePicture(QImageReader& reader)
{
    return reader.read();
}

std::optional<qint64> availableMemory()
{
    QFile file(QStringLiteral("/proc/meminfo"));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    for (const QByteArray& line : file.readAll().split('\n')) {
        if (line.startsWith("MemAvailable:"))
            return line.simplified().split(' ').value(1).toLongLong() * 1'024;
    }
    return {};
}

QString runtimeFolder()
{
    return QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + QStringLiteral("/clip");
}

// The bytes of a picture. Refuses to give more when the picture is not wanted any more or takes too long; the decoders
// then come to their end soon.
class PictureReader::Source : public QIODevice {
public:
    Source(const QByteArray& data, const std::atomic<Stop>& stop, int limitMs) : m_data(data), m_stop(stop), m_deadline(limitMs)
    {
        open(QIODevice::ReadOnly | QIODevice::Unbuffered);
    }
    qint64 size() const override { return m_data.size(); }
    bool isTooLate() const { return m_deadline.hasExpired(); }

protected:
    qint64 readData(char* target, qint64 count) override
    {
        if (m_stop != Stop::No || isTooLate())
            return -1;
        // A damaged picture can send the decoder to a place behind the end.
        const qint64 left = std::max<qint64>(m_data.size() - pos(), 0);
        // Many passes over a large picture fit into a few bytes, so the limits must be looked at often.
        count = std::min({count, left, pictureFormatOf(m_data) == PictureFormat::Jpeg ? qint64(512) : count});
        if (count <= 0)
            return 0;
        std::memcpy(target, m_data.constData() + pos(), static_cast<std::size_t>(count));
        return count;
    }
    qint64 writeData(const char*, qint64) override { return -1; }

private:
    const QByteArray m_data;
    const std::atomic<Stop>& m_stop;
    const QDeadlineTimer m_deadline;
};

PictureReader::PictureReader(const QString& markFolder, Decode decode, FreeMemory freeMemory, int limitMs)
    : m_markFolder(markFolder), m_decode(std::move(decode)), m_freeMemory(std::move(freeMemory)), m_limitMs(limitMs),
      m_thread(QThread::create([this] { work(); }))
{
    QImageReader::setAllocationLimit(512); // Qt's own is lower than what is allowed here
    QDir().mkdir(m_markFolder, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    const QList<qint64> marks = marksIn(m_markFolder);
    m_crashed = QSet(marks.begin(), marks.end());
    m_thread->start();
}

PictureReader::~PictureReader()
{
    {
        const std::scoped_lock lock(m_mutex);
        m_isEnding = true;
        m_selected.clear();
        m_others.clear();
        if (m_current)
            m_current->stop = Stop::ForGood;
    }
    m_wake.notify_one();
    m_thread->wait();
}

QString PictureReader::markOf(qint64 entry) const
{
    return m_markFolder + u'/' + markName + QString::number(entry);
}

void PictureReader::forgetCrashes()
{
    for (const qint64 entry : marksIn(m_markFolder))
        QFile::remove(markOf(entry));
    m_crashed.clear();
}

void PictureReader::read(const PictureRequest& request, QObject* context, Callback callback)
{
    auto job = std::make_shared<Job>();
    job->request = request;
    job->context = context;
    job->asker = context;
    job->callback = std::move(callback);
    if (m_crashed.contains(request.entry))
        job->request.data.clear(); // so it cannot be shown
    m_undelivered.push_back(job);
    {
        const std::scoped_lock lock(m_mutex);
        (request.isSelected ? m_selected : m_others).push_back(job);
        if (request.isSelected && m_current && !m_current->request.isSelected) {
            Stop expected = Stop::No;
            m_current->stop.compare_exchange_strong(expected, Stop::Later);
        }
    }
    m_wake.notify_one();
}

void PictureReader::cancel(const QObject* context, qint64 entry)
{
    cancelIf([&](const Job& job) { return job.asker == context && job.request.entry == entry; });
}

void PictureReader::cancelAll(const QObject* context)
{
    cancelIf([&](const Job& job) { return job.asker == context; });
}

void PictureReader::cancelIf(const std::function<bool(const Job&)>& isMeant)
{
    std::vector<std::shared_ptr<Job>> cancelled;
    std::erase_if(m_undelivered, [&](const std::shared_ptr<Job>& job) {
        if (!isMeant(*job))
            return false;
        job->stop = Stop::ForGood;
        cancelled.push_back(job);
        return true;
    });
    const auto isCancelled = [](const std::shared_ptr<Job>& job) { return job->stop == Stop::ForGood; };
    const std::scoped_lock lock(m_mutex);
    std::erase_if(m_selected, isCancelled);
    std::erase_if(m_others, isCancelled);
}

void PictureReader::work()
{
    std::unique_lock lock(m_mutex);
    while (true) {
        m_wake.wait(lock, [this] { return m_isEnding || !m_selected.empty() || !m_others.empty(); });
        if (m_isEnding)
            return;
        auto& queue = m_selected.empty() ? m_others : m_selected;
        const std::shared_ptr<Job> job = std::move(queue.front());
        queue.pop_front();
        m_current = job;
        lock.unlock();

        std::optional<QImage> image = decode(*job);

        lock.lock();
        m_current.reset();
        if (m_isEnding)
            return;
        Stop later = Stop::Later;
        if (!image && job->stop.compare_exchange_strong(later, Stop::No)) {
            m_others.push_front(job);
        } else if (image) {
            QMetaObject::invokeMethod(this, [this, weak = std::weak_ptr(job), image = std::move(*image)] {
                const std::shared_ptr<Job> job = weak.lock();
                if (!job || std::erase(m_undelivered, job) == 0)
                    return; // cancelled
                job->request.data.clear();
                if (job->context)
                    job->callback(image);
            }, Qt::QueuedConnection);
        }
    }
}

std::optional<QImage> PictureReader::decode(Job& job)
{
    if (job.request.data.isEmpty())
        return QImage();
    // Whoever restarts Clip after a crash would come to the same picture again.
    const QByteArray mark = QFile::encodeName(markOf(job.request.entry));
    if (const int file = ::open(mark.constData(), O_CREAT | O_WRONLY | O_NOFOLLOW | O_CLOEXEC, 0600); file >= 0)
        ::close(file);
    const bool isPng = pictureFormatOf(job.request.data) == PictureFormat::Png;
    Source source(isPng ? withoutTexts(job.request.data) : job.request.data, job.stop, m_limitMs);
    QImage image;
    try {
        image = decode(job.request, source);
    } catch (const std::bad_alloc&) {
        image = QImage();
    }
    ::unlink(mark.constData());
    // Some decoders take a refused read for the end of the picture and deliver a part of it.
    if (job.stop != Stop::No)
        return {};
    return source.isTooLate() ? QImage() : image;
}

QImage PictureReader::decode(const PictureRequest& request, Source& source) const
{
    const char* const format = nameOf(pictureFormatOf(request.data));
    if (!format)
        return {};
    QImageReader reader(&source, format);
    reader.setAutoDetectImageFormat(false);
    const QSize size = reader.size();
    if (size.isEmpty() || qint64(size.width()) * size.height() > mostPixels)
        return {};
    const QImage::Format pixels = reader.imageFormat();
    const qint64 bytesOfPixel = pixels == QImage::Format_Invalid ? 8 : std::max(4, QImage::toPixelFormat(pixels).bitsPerPixel() / 8);
    const qint64 needed = bytesOfPixel * size.width() * size.height();
    if (needed > mostBytes)
        return {};
    // Linux also grants memory that it does not have, so a failure would come too late.
    if (const std::optional<qint64> available = m_freeMemory(); available && *available < needed + needed / 4 + reserve)
        return {};

    reader.setAutoTransform(true);
    const bool isTurned = reader.transformation().testFlag(QImageIOHandler::TransformationRotate90);
    const QSize box = isTurned ? request.box.transposed() : request.box;
    if (size.width() > box.width() || size.height() > box.height())
        reader.setScaledSize(size.toSizeF().scaled(box, Qt::KeepAspectRatio).toSize().expandedTo({1, 1}));
    return m_decode(reader);
}

} // namespace clip::app
