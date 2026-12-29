#include "entry_list.hpp"

#include <algorithm>

namespace clip::app {

namespace {

constexpr QStringView separator = u" · ";

QDateTime copiedAt(const EntrySummary& entry)
{
    return QDateTime::fromMSecsSinceEpoch(entry.lastCopiedMs);
}

} // namespace

QString pictureFormat(const EntrySummary& entry)
{
    // "image/svg+xml; charset=…" reads "SVG".
    return QString::fromLatin1(entry.imageFormat).section(u';', 0, 0).section(u'/', 1).section(u'+', 0, 0).trimmed().toUpper();
}

QString shortened(const QString& text, qsizetype limit)
{
    return text.size() > limit ? text.left(limit) + u'…' : text;
}

QString programName(const Program& program)
{
    return readableName(program.name.isEmpty() ? program.id : program.name);
}

QString programName(const EntrySummary& entry, const Wording& wording)
{
    return entry.program ? programName(*entry.program) : wording(text::unknownSource);
}

QString rowTitle(const EntrySummary& entry, const Wording& wording)
{
    if (entry.type == EntryType::Image) {
        return entry.imageSize ? wording(text::pictureOfSize, QString::number(entry.imageSize->width()),
                                         QString::number(entry.imageSize->height()))
                               : wording(text::kindPicture);
    }
    if (entry.type == EntryType::Files) {
        const QString names = readableName(entry.title);
        return entry.fileCount > 1 ? wording.count(text::files, entry.fileCount) + QStringLiteral(": ") + names : names;
    }
    if (entry.title.isEmpty())
        return wording(entry.formatted ? text::kindFormatted : text::kindText);
    return entry.title;
}

FileType rowFileType(const EntrySummary& entry, const RowFiles* files, qsizetype number)
{
    if (files && number < files->files.size())
        return typeOf(placeOf(files->files[number].uri).name, files->isFolder(number));
    return typeOf(entry.fileCount == 1 ? entry.title : QString(), false);
}

QString rowState(const EntrySummary& entry, const Wording& wording, const RowFiles* files)
{
    const int missing = files ? files->count(FileState::NotFound) : 0;
    if (missing == 0)
        return {};
    if (entry.fileCount == 1)
        return wording(files->isFolder(0) ? text::stateFolderNotFound : text::stateNotFound);
    return wording(text::notFoundOf, wording.number(missing), wording.number(entry.fileCount));
}

QString joined(const QStringList& details)
{
    QStringList parts = details;
    parts.removeAll({});
    return parts.join(separator);
}

RowDetails rowDetailsInParts(const EntrySummary& entry, const Wording& wording, QDate today, const RowFiles* files)
{
    const QDateTime moment = copiedAt(entry);
    RowDetails details{entry.pinned ? wording.moment(moment, today) : wording.time(moment), programName(entry, wording), {}};
    if (entry.type == EntryType::Image) {
        const QString format = pictureFormat(entry);
        details.rest = (format.isEmpty() ? QString() : format + QStringLiteral(", ")) + wording.size(entry.size);
    } else if (entry.type == EntryType::Files) {
        const QString size = entry.filesSize ? wording.size(*entry.filesSize) : QString();
        if (entry.fileCount == 1)
            details.rest = wordsOf(rowFileType(entry, files, 0), wording) + (size.isEmpty() ? QString() : QStringLiteral(", ") + size);
        else if (!size.isEmpty())
            details.rest = wording(text::sizeTogether, size);
    } else if (entry.formatted && !entry.title.isEmpty()) {
        details.rest = wording(text::formattedMark);
    }
    return details;
}

RowDetails quickRowDetails(const EntrySummary& entry, const Wording& wording, const QDateTime& now, const RowFiles* files)
{
    RowDetails details{entry.pinned ? wording(text::isPinned) : wording.ago(copiedAt(entry), now), programName(entry, wording), {}};
    if (entry.type == EntryType::Files && entry.fileCount == 1)
        details.rest = wordsOf(rowFileType(entry, files, 0), wording);
    else if (entry.type != EntryType::Image && entry.formatted && !entry.title.isEmpty())
        details.rest = wording(text::formattedMark);
    return details;
}

Icon rowIcon(const EntrySummary& entry)
{
    switch (entry.type) {
    case EntryType::Link: return Icon::Link;
    case EntryType::Image: return Icon::Image;
    case EntryType::Files: return Icon::File;
    case EntryType::Text: break;
    }
    return Icon::Text;
}

EntryList::EntryList(Wording wording, Clock clock, Order order, int most, QObject* parent)
    : QAbstractListModel(parent), m_wording(std::move(wording)), m_clock(std::move(clock)), m_order(order), m_most(most)
{
    m_midnight.setSingleShot(true);
    m_midnight.setTimerType(Qt::PreciseTimer);
    connect(&m_midnight, &QTimer::timeout, this, &EntryList::checkDay);
    m_today = m_clock().date();
    checkDay();
    m_wording.onChange(this, [this] {
        if (rowCount() > 0)
            emit dataChanged(index(0), index(rowCount() - 1));
    });
}

void EntryList::checkDay()
{
    const QDateTime now = m_clock();
    // Not in one step until midnight: timers stand still while the computer sleeps.
    const qint64 untilMidnight = now.msecsTo(now.date().addDays(1).startOfDay());
    m_midnight.start(static_cast<int>(std::clamp<qint64>(untilMidnight + 1, 1, 60'000)));
    if (now.date() == m_today)
        return;
    emit layoutAboutToBeChanged();
    m_today = now.date();
    emit layoutChanged(); // the headings also change the height of the rows
    emit dayChanged();
}

int EntryList::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : m_most > 0 ? std::min(loaded(), m_most) : loaded();
}

const EntryList::Row& EntryList::row(int number) const
{
    auto index = static_cast<std::size_t>(number);
    // So many of the others stand before the pinned ones.
    const std::size_t before = m_order == Order::Quick ? std::min<std::size_t>(m_others.size(), 5) : 0;
    if (index < before)
        return m_others[index];
    index -= before;
    return index < m_pinned.size() ? m_pinned[index] : m_others[before + index - m_pinned.size()];
}

const EntrySummary& EntryList::at(int number) const
{
    return row(number).entry;
}

QString EntryList::headingOf(int number) const
{
    const Row& row = this->row(number);
    return row.entry.pinned ? m_wording(text::pinned) : m_wording.heading(row.day, m_today);
}

QVariant EntryList::data(const QModelIndex& index, int role) const
{
    if (!checkIndex(index, CheckIndexOption::IndexIsValid))
        return {};
    const Row& row = this->row(index.row());
    switch (role) {
    case Qt::DisplayRole:
        return rowTitle(row.entry, m_wording);
    case DetailsRole: {
        const RowDetails details = this->details(index.row());
        return joined({details.time, details.program, details.rest});
    }
    case Qt::ToolTipRole:
        return m_hasDetails ? QString() : QStringLiteral("<qt>%1</qt>").arg(data(index, DetailsRole).toString().toHtmlEscaped());
    case StateRole:
        return rowState(row.entry, m_wording, files(index.row()));
    case HeadingRole: {
        if (m_order == Order::Quick)
            return QString();
        const auto others = static_cast<int>(m_pinned.size());
        const bool first = index.row() == 0 || index.row() == others
            || (index.row() > others && this->row(index.row() - 1).day != row.day);
        return first ? headingOf(index.row()) : QString();
    }
    case Qt::AccessibleTextRole: {
        QStringList parts{m_order == Order::Quick ? QString() : headingOf(index.row())};
        for (const int part : {static_cast<int>(Qt::DisplayRole), static_cast<int>(StateRole), static_cast<int>(DetailsRole)})
            parts << data(index, part).toString();
        parts.removeAll(QString());
        return parts.join(QStringLiteral(", "));
    }
    default:
        return {};
    }
}

int EntryList::rowOf(qint64 id) const
{
    for (int number = 0; number < rowCount(); ++number) {
        if (at(number).id == id)
            return number;
    }
    return -1;
}

int EntryList::firstToSelect() const
{
    if (rowCount() == 0)
        return -1;
    return m_order == Order::Quick || m_others.empty() ? 0 : static_cast<int>(m_pinned.size());
}

int EntryList::rowAt(const EntrySummary& entry) const
{
    if (const int same = rowOf(entry.id); same >= 0)
        return same;
    const Rows& group = entry.pinned ? m_pinned : m_others;
    const auto older = std::ranges::find_if(group, [&](const Row& row) { return row.entry.position < entry.position; });
    const auto offset = static_cast<int>((entry.pinned ? 0 : m_pinned.size()) + static_cast<std::size_t>(older - group.begin()));
    return std::min(offset, rowCount() - 1);
}

EntryList::Row EntryList::rowFor(const EntrySummary& entry) const
{
    return {entry, copiedAt(entry).date()};
}

void EntryList::reset(const ListPage& firstPage)
{
    beginResetModel();
    m_filled = m_clock();
    m_pinned.clear();
    m_others.clear();
    for (const EntrySummary& entry : firstPage.pinned)
        m_pinned.push_back(rowFor(entry));
    for (const EntrySummary& entry : firstPage.others)
        m_others.push_back(rowFor(entry));
    m_next = firstPage.next;
    m_newest = -1;
    noteNewest(firstPage.pinned);
    noteNewest(firstPage.others);
    endResetModel();
}

void EntryList::noteNewest(const QList<EntrySummary>& entries)
{
    if (!entries.isEmpty()) // the newest comes first
        m_newest = std::max(m_newest, entries.first().position);
}

bool EntryList::takeNews(const News& news)
{
    // Others that begin on a later page come with it.
    const bool hasOthers = !m_next || m_next->othersDone || m_next->othersBefore;
    const auto isNew = [&](const EntrySummary& entry) { return entry.position > m_newest; };
    const auto mayMissSome = [&](const QList<EntrySummary>& entries) { return entries.size() == News::size && isNew(entries.last()); };
    if (mayMissSome(news.pinned) || (hasOthers && mayMissSome(news.others)))
        return false;
    QList<EntrySummary> entries = news.pinned;
    if (hasOthers)
        entries += news.others;
    entries.removeIf([&](const EntrySummary& entry) { return !isNew(entry); });
    if (m_order == Order::Quick) { // one that comes also moves others across the pinned ones
        beginResetModel();
        m_filled = m_clock();
    }
    for (auto entry = entries.crbegin(); entry != entries.crend(); ++entry) // of each group the oldest first
        putOnTop(*entry);
    if (m_order == Order::Quick)
        endResetModel();
    for (const EntrySummary& entry : entries)
        m_newest = std::max(m_newest, entry.position);
    return true;
}

void EntryList::putOnTop(const EntrySummary& entry)
{
    Rows& group = entry.pinned ? m_pinned : m_others;
    if (m_order == Order::Quick) {
        for (Rows* rows : {&m_pinned, &m_others})
            std::erase_if(*rows, [&](const Row& row) { return row.entry.id == entry.id; });
        group.insert(group.begin(), rowFor(entry));
        return;
    }
    const int top = entry.pinned ? 0 : static_cast<int>(m_pinned.size());
    const int number = rowOf(entry.id);
    if (number < 0) {
        beginInsertRows({}, top, top);
        group.insert(group.begin(), rowFor(entry));
        endInsertRows();
        return;
    }
    // Moved, so that it stays selected.
    const bool isMoving = top != number && top != number + 1;
    if (isMoving)
        beginMoveRows({}, number, number, {}, top);
    if (static_cast<std::size_t>(number) < m_pinned.size())
        m_pinned.erase(m_pinned.begin() + number);
    else
        m_others.erase(m_others.begin() + (number - static_cast<std::ptrdiff_t>(m_pinned.size())));
    group.insert(group.begin(), rowFor(entry));
    if (isMoving)
        endMoveRows();
    const QModelIndex changed = index(rowOf(entry.id));
    emit dataChanged(changed, changed);
}

void EntryList::append(const ListPage& page)
{
    const auto add = [&](Rows& group, const QList<EntrySummary>& entries, std::size_t end) {
        if (entries.isEmpty())
            return;
        beginInsertRows({}, static_cast<int>(end), static_cast<int>(end) + static_cast<int>(entries.size()) - 1);
        for (const EntrySummary& entry : entries)
            group.push_back(rowFor(entry));
        endInsertRows();
    };
    add(m_pinned, page.pinned, m_pinned.size());
    add(m_others, page.others, m_pinned.size() + m_others.size());
    noteNewest(page.pinned);
    noteNewest(page.others);
    m_next = page.next;
}

bool EntryList::insert(const EntrySummary& entry)
{
    if (m_next) {
        const bool allLoaded = entry.pinned ? m_next->pinnedDone : m_next->othersDone;
        const std::optional<qint64>& loadedTo = entry.pinned ? m_next->pinnedBefore : m_next->othersBefore;
        if (!allLoaded && (!loadedTo || entry.position < *loadedTo))
            return false; // it comes with its page
    }
    Rows& group = entry.pinned ? m_pinned : m_others;
    const auto place = std::ranges::find_if(group, [&](const Row& row) { return row.entry.position < entry.position; });
    const auto number = static_cast<int>((entry.pinned ? 0 : m_pinned.size()) + static_cast<std::size_t>(place - group.begin()));
    beginInsertRows({}, number, number);
    group.insert(place, rowFor(entry));
    endInsertRows();
    return true;
}

std::optional<EntrySummary> EntryList::take(qint64 id)
{
    const int number = rowOf(id);
    if (number < 0)
        return std::nullopt;
    const EntrySummary entry = at(number);
    beginRemoveRows({}, number, number);
    const auto index = static_cast<std::size_t>(number);
    if (index < m_pinned.size())
        m_pinned.erase(m_pinned.begin() + number);
    else
        m_others.erase(m_others.begin() + static_cast<std::ptrdiff_t>(index - m_pinned.size()));
    endRemoveRows();
    return entry;
}

bool EntryList::putBack(const EntrySummary& entry)
{
    return insert(entry);
}

bool EntryList::setPinned(qint64 id, bool pinned, bool pinnedOnly)
{
    std::optional<EntrySummary> entry = take(id);
    if (!entry)
        return false;
    entry->pinned = pinned;
    return (pinned || !pinnedOnly) && insert(*entry);
}

} // namespace clip::app
