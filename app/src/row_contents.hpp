#pragma once

#include "file_checker.hpp"
#include "history_service.hpp"
#include "picture_reader.hpp"

#include <QPixmap>

#include <unordered_map>

namespace clip::app {

// The files of an entry, the first 200 of them, with what is known about each now.
struct RowFiles {
    qint64 position = 0; // a repeated copy brings new details
    QList<FileDetails> files;
    QList<FileNow> now;

    bool isFolder(qsizetype number) const { return files[number].isFolder.value_or(now[number].isFolder); }
    int count(FileState state) const;
};

// What the rows in view show beyond their summaries: thumbnails, and the files with their states. Everything is in
// memory only. One entry is read at a time, and only for rows that can be seen.
class RowContents : public QObject {
    Q_OBJECT
public:
    RowContents(HistoryService& service, PictureReader& pictures, FileChecker& checker, int staleMs = 30'000,
                qint64 pictureLimit = 32 * 1024 * 1024);
    ~RowContents() override;

    // The rows that can be seen, from top to bottom, and the size of a thumbnail in pixels of the screen.
    void show(const QList<EntrySummary>& inView, QSize box);
    // Checks the files of the selected entry, also those on the network. Id 0 if nothing or something else is selected.
    void select(const EntrySummary& entry, const QList<FileDetails>& files);
    void checkAgain();
    // Drops what is known of an entry, or everything.
    void forget(qint64 id);
    void clear();

    const QPixmap* picture(qint64 id) const; // null if it is not there, or cannot be shown
    const RowFiles* files(const EntrySummary& entry) const;
    // Whether every row in view has all of it: its thumbnail in the present size, or its files with their states.
    bool isComplete() const;
    qsizetype pictureCount() const { return static_cast<qsizetype>(m_thumbnails.size()); }

signals:
    void changed(qint64 id);

private:
    struct Thumbnail {
        QPixmap picture;
        QSize box;
        quint64 used = 0;
    };
    struct Files : RowFiles {
        quint64 used = 0;
        QElapsedTimer checked;
        std::unique_ptr<QObject> asker; // whose questions to the checker can be withdrawn
    };

    void next();
    bool needsReading(const EntrySummary& entry) const;
    void take(const EntrySummary& entry, const RowSource& source);
    Files& keep(const EntrySummary& entry, const QList<FileDetails>& files);
    void check(qint64 id);
    void stopChecking(Files& files);
    void stopDecoding();
    bool isInView(qint64 id) const;
    void trim();

    HistoryService& m_service;
    PictureReader& m_pictures;
    FileChecker& m_checker;
    const int m_staleMs;
    const qint64 m_pictureLimit;

    QList<EntrySummary> m_inView;
    QSize m_box;
    qint64 m_selected = 0;
    std::unordered_map<qint64, Thumbnail> m_thumbnails;
    std::unordered_map<qint64, Files> m_files;
    QSet<qint64> m_unshowable;
    QSet<qint64> m_unread;   // failed, not tried again before the rows in view change
    quint64 m_clock = 0;     // counts uses
    bool m_isReading = false;
    quint64 m_reading = 0;   // what is read for an earlier number is dropped
    qint64 m_decoding = 0;
};

} // namespace clip::app
