#pragma once

#include "clipboard_source.hpp"
#include "handover.hpp"

#include <QDateTime>
#include <QObject>

namespace clip::recorder {

// Hears what the reader does. All calls come in the reader's thread.
class ReadingListener {
public:
    virtual ~ReadingListener() = default;
    // A reading begins, or goes on with its next stage.
    virtual void readingBegins(const QByteArray& fingerprint, handover::Stage stage, QDeadlineTimer deadline) = 0;
    // What would be recorded if nothing more came.
    virtual void readSoFar(const NewEntry& entry) = 0;
    // `entry` exists if something was taken.
    virtual void readingEnds(handover::ReadingResult result, const std::optional<NewEntry>& entry, bool onlyIfNew) = 0;
    virtual void problem(handover::ProblemKind kind) = 0;
};

struct Limits {
    qint64 bytes = 64 * 1024 * 1024; // of one copy
    int readingMs = 10'000;
    int fileDetailsMs = 500;
};

// Decides what is taken from an offered content.
class Reader : public QObject {
    Q_OBJECT
public:
    // What is known about a local file now; may block.
    using FileLookup = std::function<FileDetails(const QByteArray& uri)>;

    Reader(ClipboardSource& source, ReadingListener& listener, const Limits& limits = {}, FileLookup lookUp = {});

    // The content that is already there is read as far as clip's knowledge of it allows.
    void begin(const handover::Welcome& known);
    void setPaused(bool on);

private:
    void takeChange(const Change& change);
    void read(const Change& change, QDateTime copiedAt, bool onlyIfNew);
    QList<FileDetails> detailsOf(const QByteArrayList& addresses) const;

    ClipboardSource& m_source;
    ReadingListener& m_listener;
    const Limits m_limits;
    const FileLookup m_lookUp;
    bool m_isReading = false;
    std::optional<Change> m_waiting; // came while another content was read
    QDateTime m_waitingSince;
};

} // namespace clip::recorder
