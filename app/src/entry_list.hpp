#pragma once

#include "history_service.hpp"
#include "file_types.hpp"
#include "icons.hpp"
#include "row_contents.hpp"
#include "wording.hpp"

#include <QAbstractListModel>
#include <QTimer>

#include <functional>
#include <vector>

namespace clip::app {

using Clock = std::function<QDateTime()>;

// The texts of a row.
QString rowTitle(const EntrySummary& entry, const Wording& wording);
struct RowDetails {
    QString time;
    QString program; // or that it is unknown
    QString rest; // may be empty
};
// `files` is null as long as nothing but the summary is known.
RowDetails rowDetailsInParts(const EntrySummary& entry, const Wording& wording, QDate today, const RowFiles* files);
// For the small window: the time in words, no format and no sizes.
RowDetails quickRowDetails(const EntrySummary& entry, const Wording& wording, const QDateTime& now, const RowFiles* files);
QString joined(const QStringList& details); // without the empty ones
QString rowState(const EntrySummary& entry, const Wording& wording, const RowFiles* files); // empty if there is nothing to say
FileType rowFileType(const EntrySummary& entry, const RowFiles* files, qsizetype number);
Icon rowIcon(const EntrySummary& entry);
QString pictureFormat(const EntrySummary& entry); // PNG, empty if unknown
QString shortened(const QString& text, qsizetype limit); // with an ellipsis
QString programName(const Program& program);
QString programName(const EntrySummary& entry, const Wording& wording);

// The loaded entries, pinned ones and others, both newest first.
class EntryList : public QAbstractListModel {
    Q_OBJECT
public:
    enum Role { HeadingRole = Qt::UserRole + 1, DetailsRole, StateRole };

    enum class Order {
        ByDay, // the pinned ones, then the others, with headings
        Quick  // five others, the pinned ones, the rest of the others. For one page of the store, so without append()
    };

    EntryList(Wording wording, Clock clock, QObject* parent = nullptr) : EntryList(std::move(wording), std::move(clock), Order::ByDay, 0, parent) {}
    // Lists at most so many rows, 0: all. The other entries stay loaded.
    EntryList(Wording wording, Clock clock, Order order, int most, QObject* parent = nullptr);

    // Where thumbnails and files of the rows come from. What changes there is for the view to draw again.
    void setContents(const RowContents& contents) { m_contents = &contents; }
    const QPixmap* picture(int row) const { return m_contents ? m_contents->picture(at(row).id) : nullptr; }
    const RowFiles* files(int row) const { return m_contents ? m_contents->files(at(row)) : nullptr; }

    // Whether the rows are drawn with their details; else those are in the tool tip.
    void setHasDetails(bool hasDetails) { m_hasDetails = hasDetails; }

    RowDetails details(int row) const
    {
        return m_order == Order::Quick ? quickRowDetails(at(row), m_wording, m_filled, files(row))
                                       : rowDetailsInParts(at(row), m_wording, m_today, files(row));
    }

    int rowCount(const QModelIndex& parent = {}) const override;
    int loaded() const { return static_cast<int>(m_pinned.size() + m_others.size()); } // also those that have no row
    QVariant data(const QModelIndex& index, int role) const override;

    const EntrySummary& at(int row) const;
    int rowOf(qint64 id) const; // -1 if it is not loaded
    // The row that a new list selects: the first entry under a day heading, else the first pinned one, else -1. With
    // the order Quick the first one.
    int firstToSelect() const;
    bool hasOthers() const { return !m_others.empty(); }
    // The row of the entry itself, or of the one that has taken its place.
    int rowAt(const EntrySummary& entry) const;

    void reset(const ListPage& firstPage);
    void append(const ListPage& page);
    const std::optional<Cursor>& next() const { return m_next; }

    // Both return whether the entry is in the list afterwards; its place may be in the part that is not loaded yet.
    bool setPinned(qint64 id, bool pinned, bool pinnedOnly);
    bool putBack(const EntrySummary& entry);
    std::optional<EntrySummary> take(qint64 id);

    // Puts entries that have been recorded since on top of their group; one that is here already moves there. If there
    // may be more of them than `news` holds, changes nothing and returns false.
    bool takeNews(const News& news);

    // The words of the search, marked by whoever draws the rows.
    void setWords(const QString& words) { m_words = words; }
    const QString& words() const { return m_words; }

    QDate today() const { return m_today; }

signals:
    void dayChanged();

private:
    struct Row {
        EntrySummary entry;
        QDate day; // worked out once, because time zones make it slow
    };
    using Rows = std::vector<Row>;

    Row rowFor(const EntrySummary& entry) const;
    const Row& row(int number) const;
    QString headingOf(int number) const;
    bool insert(const EntrySummary& entry);
    void putOnTop(const EntrySummary& entry);
    void noteNewest(const QList<EntrySummary>& entries);
    void checkDay();

    const Wording m_wording;
    const Clock m_clock;
    const Order m_order;
    const int m_most;
    QDateTime m_filled; // when the rows came; the times in words are from then
    QPointer<const RowContents> m_contents;
    Rows m_pinned;
    Rows m_others;
    std::optional<Cursor> m_next;
    qint64 m_newest = -1; // the highest position that has been in this list; everything above it is new
    QString m_words;
    bool m_hasDetails = true;
    QDate m_today;
    QTimer m_midnight;
};

} // namespace clip::app
