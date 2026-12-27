#pragma once

#include "history_service.hpp"
#include "icons.hpp"
#include "wording.hpp"

#include <QAbstractListModel>
#include <QTimer>

#include <functional>
#include <vector>

namespace clip::app {

using Clock = std::function<QDateTime()>;

// The texts of a row.
QString rowTitle(const EntrySummary& entry, const Wording& wording);
QString rowDetails(const EntrySummary& entry, const Wording& wording, QDate today);
Icon rowIcon(const EntrySummary& entry);
QString pictureFormat(const EntrySummary& entry); // PNG, empty if unknown
QString programName(const EntrySummary& entry, const Wording& wording);

// The loaded entries: the pinned ones, then the others, both newest first.
class EntryList : public QAbstractListModel {
    Q_OBJECT
public:
    enum Role { HeadingRole = Qt::UserRole + 1, DetailsRole };

    EntryList(Wording wording, Clock clock, QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;

    const EntrySummary& at(int row) const;
    int rowOf(qint64 id) const; // -1 if it is not loaded
    // The row that a new list selects: the first entry under a day heading, else the first pinned one, else -1.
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
    Rows m_pinned;
    Rows m_others;
    std::optional<Cursor> m_next;
    qint64 m_newest = -1; // the highest position that has been in this list; everything above it is new
    QString m_words;
    QDate m_today;
    QTimer m_midnight;
};

} // namespace clip::app
