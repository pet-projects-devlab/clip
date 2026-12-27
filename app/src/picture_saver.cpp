#include "picture_saver.hpp"
#include "picture_reader.hpp"

#include <QFileDialog>
#include <QSaveFile>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>
#include <unistd.h>

namespace clip::app {

namespace {

using Result = PictureSaver::Result;

Result reasonOf(int error)
{
    switch (error) {
    case ENOSPC:
    case EDQUOT:
        return Result::DiskFull;
    case EACCES:
    case EPERM:
    case EROFS:
        return Result::NoAccess;
    default:
        return Result::Failed;
    }
}

Result write(const QString& path, const QByteArray& data, const WriteSome& writeSome)
{
    QSaveFile file(path); // a new file beside it takes its place when it is complete
    errno = 0;
    if (!file.open(QIODevice::WriteOnly)) {
        const int error = errno;
        const QFileInfo target(path);
        const bool isRefused = target.exists() ? !target.isWritable() : QFileInfo(target.path()).isDir() && !QFileInfo(target.path()).isWritable();
        return isRefused ? Result::NoAccess : reasonOf(error);
    }
    for (qsizetype done = 0; done < data.size();) {
        const ssize_t written = writeSome(file.handle(), data.constData() + done, static_cast<std::size_t>(data.size() - done));
        if (written < 0 && errno == EINTR)
            continue;
        if (written <= 0) {
            const Result reason = written == 0 ? Result::Failed : reasonOf(errno);
            file.cancelWriting(); // the file beside it is removed
            return reason;
        }
        done += written;
    }
    errno = 0;
    return file.commit() ? Result::Saved : reasonOf(errno);
}

} // namespace

ssize_t writeSome(int file, const void* data, std::size_t size)
{
    return ::write(file, data, size);
}

QString pictureExtension(const QByteArray& data, const QByteArray& format)
{
    switch (pictureFormatOf(data)) {
    case PictureFormat::Png: return QStringLiteral("png");
    case PictureFormat::Jpeg: return QStringLiteral("jpg");
    case PictureFormat::Bmp: return QStringLiteral("bmp");
    case PictureFormat::Gif: return QStringLiteral("gif");
    case PictureFormat::Unknown: break;
    }
    // "image/svg+xml; charset=…" gives "svg".
    const QByteArray name = format.toLower().split(';').constFirst().split('+').constFirst().trimmed();
    const QByteArray offered = name.startsWith("image/") ? name.sliced(6) : QByteArray();
    const bool isUsable = !offered.isEmpty() && offered.size() <= 10
        && std::ranges::all_of(offered, [](char letter) { return (letter >= 'a' && letter <= 'z') || (letter >= '0' && letter <= '9'); });
    return isUsable ? QString::fromLatin1(offered) : QStringLiteral("bin");
}

void askForFile(QWidget* parent, const QString& suggested, const QString& suffix, const std::function<void(const QString&)>& done)
{
    const QFileInfo file(suggested);
    auto* dialog = new QFileDialog(parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setAcceptMode(QFileDialog::AcceptSave); // asks before it replaces a file
    dialog->setFileMode(QFileDialog::AnyFile);
    dialog->setDefaultSuffix(suffix);
    dialog->setNameFilter(QStringLiteral("%1 (*.%2)").arg(suffix.toUpper(), suffix));
    dialog->setDirectory(file.path());
    dialog->selectFile(file.fileName());
    // The desktop's dialog tells the address, also of a place on another computer, and then the path if there is one.
    // Qt's own dialog tells only the path.
    const auto isAnswered = std::make_shared<bool>(false);
    const auto answer = [done, isAnswered](const QString& path) {
        if (!std::exchange(*isAnswered, true))
            done(path);
    };
    QObject::connect(dialog, &QFileDialog::urlSelected, parent, [answer](const QUrl& url) { answer(url.toLocalFile()); });
    QObject::connect(dialog, &QFileDialog::fileSelected, parent, answer);
    dialog->open();
}

struct PictureSaver::Shared {
    std::mutex mutex;
    std::condition_variable wake;
    int running = 0;
    PictureSaver* saver = nullptr; // null when it is gone
};

PictureSaver::PictureSaver(WriteSome write) : m_write(std::move(write)), m_shared(std::make_shared<Shared>())
{
    m_shared->saver = this;
}

PictureSaver::~PictureSaver()
{
    std::unique_lock lock(m_shared->mutex);
    m_shared->saver = nullptr;
    // A drive that does not answer must not keep the program for ever. What is left then is a file beside the target.
    m_shared->wake.wait_for(lock, std::chrono::seconds(5), [this] { return m_shared->running == 0; });
}

void PictureSaver::save(const QString& path, const QByteArray& data, const std::function<void(Result)>& callback)
{
    {
        const std::scoped_lock lock(m_shared->mutex);
        ++m_shared->running;
    }
    try {
        std::thread([shared = m_shared, write = m_write, path, data, callback] {
            const Result result = clip::app::write(path, data, write);
            const std::scoped_lock lock(shared->mutex);
            --shared->running;
            if (shared->saver)
                QMetaObject::invokeMethod(shared->saver, [callback, result] { callback(result); }, Qt::QueuedConnection);
            shared->wake.notify_all();
        }).detach();
    } catch (const std::system_error&) {
        {
            const std::scoped_lock lock(m_shared->mutex);
            --m_shared->running;
        }
        QMetaObject::invokeMethod(this, [callback] { callback(Result::Failed); }, Qt::QueuedConnection);
    }
}

} // namespace clip::app
