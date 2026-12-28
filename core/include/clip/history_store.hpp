#pragma once

#include <QByteArray>
#include <QList>
#include <QSet>
#include <QSize>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <utility>
#include <variant>
#include <vector>

namespace clip {

// The values are stored in the history file.
enum class EntryType { Text = 1, Link = 2, Image = 3, Files = 4 };

enum class StoreError {
    NothingToSave,
    NotFound,
    DiskFull,
    Busy,
    NoAccess,
    Damaged,
    NewerVersion,
    NotClipHistory,
    Interrupted,  // a rewrite was asked to stop
    CopyRejected, // a rewrite made a copy that is not complete
    Failed
};

// A value, or the reason why there is none.
template <class T>
class [[nodiscard]] Result {
public:
    Result(T value) : m_content(std::in_place_index<0>, std::move(value)) {}
    Result(StoreError error) : m_content(std::in_place_index<1>, error) {}

    bool ok() const { return m_content.index() == 0; }
    explicit operator bool() const { return ok(); }
    T& value() { return std::get<0>(m_content); }
    const T& value() const { return std::get<0>(m_content); }
    StoreError error() const { return std::get<1>(m_content); }

private:
    std::variant<T, StoreError> m_content;
};

template <>
class [[nodiscard]] Result<void> {
public:
    Result() = default;
    Result(StoreError error) : m_error(error) {}

    bool ok() const { return !m_error; }
    explicit operator bool() const { return ok(); }
    StoreError error() const { return m_error.value(); }

private:
    std::optional<StoreError> m_error;
};

// One format of a copy, under the name in which the program offered it.
struct Format {
    QByteArray name;
    QByteArray data;
    bool operator==(const Format&) const = default;
};

// A copied file: its address and what was known about it at copy time.
struct FileDetails {
    QByteArray uri; // percent-encoded
    std::optional<bool> isFolder;
    std::optional<qint64> size;
    std::optional<qint64> modifiedMs;
    bool operator==(const FileDetails&) const = default;
};

struct Program {
    QString id;
    QString name;
    bool operator==(const Program&) const = default;
};

struct NewEntry {
    QList<Format> formats;
    QList<FileDetails> files;
    std::optional<Program> program;
    std::optional<QSize> imageSize;
    qint64 copiedAtMs = 0; // UTC
    bool operator==(const NewEntry&) const = default;
};

struct EntrySummary {
    qint64 id = 0;
    qint64 position = 0; // grows with every copy; the newest entry has the highest
    EntryType type = EntryType::Text;
    bool formatted = false;
    bool pinned = false;
    bool searchableInPart = false; // only the beginning of a very long text is searchable
    QString title;
    std::optional<Program> program;
    qint64 firstCopiedMs = 0;
    qint64 lastCopiedMs = 0;
    qint64 size = 0; // of the entry's own formats
    std::optional<QSize> imageSize;
    QByteArray imageFormat; // name of the first picture format, empty if there is none
    int fileCount = 0;
    std::optional<qint64> filesSize; // sum of the known sizes
    bool operator==(const EntrySummary&) const = default;
};

struct Entry {
    EntrySummary summary;
    QList<Format> formats;
    QList<FileDetails> files;
};

// Everything given must apply; what is empty does not limit.
struct Query {
    QString words;
    QSet<EntryType> types;
    bool pinnedOnly = false;
    std::optional<QString> programId;
    std::optional<qint64> fromMs; // time of the latest copy, included
    std::optional<qint64> toMs;   // excluded
};

// What the history keeps; what is empty does not limit. Pinned entries always stay.
struct KeepRules {
    std::optional<int> days = {};        // since the latest copy
    std::optional<int> pictureDays = {}; // the same for pictures
    std::optional<qint64> entries = {};  // unpinned ones
    std::optional<qint64> bytes = {};    // of the history files
    bool operator==(const KeepRules&) const = default;
};

class Database;

// `clip/history.db` in the user's data folder.
QString defaultHistoryPath();

// The history file. Use one object from one thread, and only one for a file: opening ends the undo time of
// everything that is deleted.
class HistoryStore {
public:
    struct Opened {
        std::unique_ptr<HistoryStore> store;
        std::optional<QString> damagedFile; // where a damaged history was put aside
    };

    // Creates the file if there is none. A few entries that are still
    // deleted are erased; many stay hidden and wait for eraseSome(). A damaged history is put
    // aside, and an empty one takes its place.
    static Result<Opened> open(const QString& path);
    // Does the same after an operation has reported Damaged. Destroy the store first.
    static Result<Opened> replaceDamaged(const QString& path);


    // Puts an empty history in the place of this one, also of a damaged one. No store may be open on it here. If it fails,
    // the history is as before. The old file, and damaged ones that were kept, only get other names: overwrite() them.
    static Result<Opened> startEmpty(const QString& path);
    static QStringList replacedFiles(const QString& path);
    // Overwrites a replaced file and removes it; from any thread. Asked to stop, it ends with Interrupted, and the file stays.
    static Result<void> overwrite(const QString& file, std::stop_token stop = {});

    ~HistoryStore();

    // Saves a copy as the newest entry and returns its id.
    Result<qint64> add(const NewEntry& copy);
    Result<Entry> entry(qint64 id);
    Result<void> setPinned(qint64 id, bool pinned);

    // Hides entries and returns a number for undoing it. Ids that do not exist are ignored.
    Result<qint64> remove(const QList<qint64>& ids);
    // Undoes a deletion that is not erased yet; returns how many entries came back.
    Result<int> restore(qint64 deletion);
    // Ends the undo time: the entries are overwritten in every file of the history. Busy means that another
    // process still reads them; the next save, erase or opening then finishes the work.
    Result<void> erase(qint64 deletion);

    // Entries go for good in two steps: they are hidden at once and erased later.
    enum class Reason { Limit = -1, Clearing = -2 }; // stored in the file
    struct EntryAt {
        qint64 id = 0;
        qint64 position = 0;
    };
    struct Range { // times of the latest copy
        std::optional<qint64> fromMs = {}; // included
        std::optional<qint64> toMs = {};   // excluded
        bool picturesOnly = false;
        QStringList programIds = {}; // empty: of every program and of none
    };
    struct ProgramCount {
        Program program;
        qint64 entries = 0; // without the pinned ones
        qint64 pinned = 0;
    };
    struct Waiting { // hidden, but still in the file
        qint64 entries = 0;
        qint64 cleared = 0; // of them because of a clearing
        bool isMuch = false; // eraseTexts() is quicker
        bool isCleanUpLeft = false; // erased data may still stand in the log or in free pages
    };
    // The unpinned entries that the rules or the range name, the oldest first. The size to come is estimated, so that
    // rather too few entries go.
    Result<QList<EntryAt>> outdated(const KeepRules& rules, qint64 nowMs);
    Result<QList<EntryAt>> inRange(const Range& range);
    // Leaves out what has been pinned or copied again meanwhile. Returns how many entries went.
    Result<int> hide(const QList<EntryAt>& entries, Reason reason);
    Result<Waiting> waiting();
    // About what the pinned entries take in the file.
    Result<qint64> pinnedBytes();
    // Erases up to so many of them, those of clearings first, then the newest; fewer if they are large. If none waits,
    // it only cleans up. Asked to stop, from any thread, it ends quickly: with Interrupted if nothing was erased.
    Result<Waiting> eraseSome(int entries, std::stop_token stop = {});
    // Takes the texts of all of them out at once by indexing the rest anew. The entries then go quickly.
    Result<void> eraseTexts(std::stop_token stop = {});

    // SQLite can leave stale copies of erased data in unused space of the file. A rewrite replaces the file with
    // a clean one; it does nothing if none is due. It takes seconds for a large history, so call it when the
    // program is idle, and ask it to stop, from any thread, when there is other work: then it ends quickly with
    // Interrupted and stays due. It needs free disk space of the size of the history and reports Busy if any
    // other connection to the history is open.
    Result<bool> isRewriteDue();
    Result<void> rewrite(std::stop_token stop = {});

    // The newest matching entries. For the next page give the position of the last entry of this one.
    Result<QList<EntrySummary>> page(const Query& query, int limit, std::optional<qint64> beforePosition = {});
    // How many entries match, on all pages together.
    Result<qint64> count(const Query& query);
    // The programs that have entries, the most recently used first.
    Result<QList<Program>> programs();
    // The same with the number of their entries.
    Result<QList<ProgramCount>> programCounts();

private:
    struct Private;
    friend class StoreAccess;

    explicit HistoryStore(std::unique_ptr<Private> d);
    static Result<Opened> open(const QString& path, const std::vector<std::function<void(Database&)>>& schemaSteps);
    static std::unique_ptr<HistoryStore> openFile(const QString& path,
                                                  const std::vector<std::function<void(Database&)>>& schemaSteps);

    std::unique_ptr<Private> d;
};

} // namespace clip
