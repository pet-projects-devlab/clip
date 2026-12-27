#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

#include <functional>
#include <memory>

class QWidget;

namespace clip::app {

// Asks for a file name. `suggested` is a whole path; `done` is not called if the user changes their mind.
using ChooseFile = std::function<void(QWidget* parent, const QString& suggested, const QString& suffix, const std::function<void(const QString& path)>& done)>;
void askForFile(QWidget* parent, const QString& suggested, const QString& suffix, const std::function<void(const QString& path)>& done);

using WriteSome = std::function<ssize_t(int file, const void* data, std::size_t size)>; // like write()
ssize_t writeSome(int file, const void* data, std::size_t size);

// By the first bytes, else by the name under which it was offered: png, webp, bin.
QString pictureExtension(const QByteArray& data, const QByteArray& format);

// Writes files in threads of their own, each completely or not at all.
class PictureSaver : public QObject {
    Q_OBJECT
public:
    enum class Result { Saved, NoAccess, DiskFull, Failed };

    explicit PictureSaver(WriteSome write = writeSome);
    ~PictureSaver() override; // waits up to 5 seconds for what is being written

    // The answer comes in this object's thread, and not at all once this object is gone.
    void save(const QString& path, const QByteArray& data, const std::function<void(Result)>& callback);

private:
    struct Shared;
    const WriteSome m_write;
    std::shared_ptr<Shared> m_shared;
};

} // namespace clip::app
