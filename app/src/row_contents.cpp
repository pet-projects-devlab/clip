#include "row_contents.hpp"

#include <algorithm>

namespace clip::app {

namespace {

constexpr std::size_t mostFileRows = 500;

qint64 bytesOf(const QPixmap& picture) { return qint64{4} * picture.width() * picture.height(); }

} // namespace

int RowFiles::count(FileState state) const
{
    return static_cast<int>(std::ranges::count(now, state, &FileNow::state));
}

RowContents::RowContents(HistoryService& service, PictureReader& pictures, FileChecker& checker, int staleMs, qint64 pictureLimit)
    : m_service(service), m_pictures(pictures), m_checker(checker), m_staleMs(staleMs), m_pictureLimit(pictureLimit)
{
}

RowContents::~RowContents()
{
    clear();
}

bool RowContents::isInView(qint64 id) const
{
    return std::ranges::find(m_inView, id, &EntrySummary::id) != m_inView.end();
}

const QPixmap* RowContents::picture(qint64 id) const
{
    const auto found = m_thumbnails.find(id);
    return found == m_thumbnails.end() ? nullptr : &found->second.picture;
}

const RowFiles* RowContents::files(const EntrySummary& entry) const
{
    const auto found = m_files.find(entry.id);
    return found == m_files.end() || found->second.position != entry.position ? nullptr : &found->second;
}

void RowContents::show(const QList<EntrySummary>& inView, QSize box)
{
    m_inView = inView;
    m_box = box;
    m_unread.clear();
    for (const EntrySummary& entry : m_inView) {
        if (const auto found = m_thumbnails.find(entry.id); found != m_thumbnails.end())
            found->second.used = ++m_clock;
        if (const auto found = m_files.find(entry.id); found != m_files.end())
            found->second.used = ++m_clock;
    }
    for (auto& [id, files] : m_files) {
        if (id != m_selected && !isInView(id))
            stopChecking(files);
    }
    if (m_decoding != 0 && !isInView(m_decoding))
        stopDecoding();
    next();
}

bool RowContents::needsReading(const EntrySummary& entry) const
{
    if (m_unread.contains(entry.id))
        return false;
    if (entry.type == EntryType::Files)
        return !files(entry);
    if (entry.type != EntryType::Image || m_unshowable.contains(entry.id))
        return false;
    const auto found = m_thumbnails.find(entry.id);
    return found == m_thumbnails.end() || found->second.box != m_box;
}

bool RowContents::isComplete() const
{
    return !m_isReading && m_decoding == 0 && std::ranges::none_of(m_inView, [this](const EntrySummary& entry) {
        const RowFiles* const known = entry.type == EntryType::Files ? files(entry) : nullptr;
        return needsReading(entry) || (known && known->count(FileState::Unknown) > 0);
    });
}

void RowContents::next()
{
    for (const EntrySummary& entry : m_inView) {
        if (const auto found = m_files.find(entry.id); found != m_files.end()) {
            const QElapsedTimer& checked = found->second.checked;
            if (!checked.isValid() || checked.elapsed() >= m_staleMs)
                check(entry.id);
        }
    }
    if (m_isReading || m_decoding != 0)
        return;
    const auto entry = std::ranges::find_if(m_inView, [this](const EntrySummary& entry) { return needsReading(entry); });
    if (entry == m_inView.end())
        return;
    m_isReading = true;
    m_service.rowContents(entry->id, this, [this, entry = *entry, number = m_reading](const Result<RowSource>& source) {
        m_isReading = false;
        if (!source)
            m_unread << entry.id;
        else if (number == m_reading && isInView(entry.id))
            take(entry, source.value());
        next();
    });
}

void RowContents::take(const EntrySummary& entry, const RowSource& source)
{
    if (entry.type == EntryType::Files) {
        keep(entry, source.files);
        trim();
        emit changed(entry.id);
        return;
    }
    m_decoding = entry.id;
    m_pictures.read({entry.id, source.picture, m_box, false}, this, [this, id = entry.id, box = m_box](const QImage& image) {
        m_decoding = 0;
        if (image.isNull())
            m_unshowable << id;
        else
            m_thumbnails[id] = {QPixmap::fromImage(image), box, ++m_clock};
        trim();
        emit changed(id);
        next();
    });
}

RowContents::Files& RowContents::keep(const EntrySummary& entry, const QList<FileDetails>& files)
{
    Files& kept = m_files[entry.id];
    if (kept.position != entry.position || kept.files != files) {
        stopChecking(kept);
        kept.checked.invalidate();
        kept.position = entry.position;
        kept.files = files;
        kept.now = QList<FileNow>(files.size());
    }
    kept.used = ++m_clock;
    return kept;
}

void RowContents::select(const EntrySummary& entry, const QList<FileDetails>& files)
{
    m_selected = entry.id;
    if (entry.id == 0 || entry.type != EntryType::Files)
        return;
    keep(entry, files.first(std::min<qsizetype>(files.size(), RowSource::mostFiles)));
    trim();
    emit changed(entry.id);
    check(entry.id);
}

// Files on the network are checked for the selected entry only, so that no server is woken by looking at the list.
void RowContents::check(qint64 id)
{
    Files& files = m_files.at(id);
    stopChecking(files);
    files.checked.start();
    QList<FileDetails> asked;
    QList<qsizetype> numbers;
    for (qsizetype i = 0; i < files.files.size(); ++i) {
        if (id == m_selected || !m_checker.isOnNetwork(files.files[i].uri)) {
            asked << files.files[i];
            numbers << i;
        }
    }
    if (asked.isEmpty())
        return;
    files.asker = std::make_unique<QObject>();
    m_checker.check(asked, id == m_selected ? FileChecker::Priority::Selected : FileChecker::Priority::Rows, files.asker.get(),
                    [this, id, numbers](const QList<FileNow>& now) {
        QList<FileNow>& known = m_files.at(id).now; // without it, its asker would be gone too
        const QList<FileNow> before = known;
        for (qsizetype i = 0; i < numbers.size(); ++i)
            known[numbers[i]] = now[i];
        if (known != before)
            emit changed(id);
    });
}

void RowContents::stopChecking(Files& files)
{
    if (!files.asker)
        return;
    m_checker.cancelAll(files.asker.get());
    files.asker.reset();
    // What was not answered is asked again when the row comes back.
    if (std::ranges::any_of(files.now, [](const FileNow& now) { return now.state == FileState::Unknown || now.state == FileState::NotChecked; }))
        files.checked.invalidate();
}

void RowContents::stopDecoding()
{
    if (m_decoding != 0)
        m_pictures.cancel(this, m_decoding);
    m_decoding = 0;
}

void RowContents::checkAgain()
{
    for (auto& [id, files] : m_files)
        files.checked.invalidate();
    if (m_files.contains(m_selected))
        check(m_selected);
    next();
}

void RowContents::forget(qint64 id)
{
    ++m_reading;
    if (m_decoding == id)
        stopDecoding();
    m_thumbnails.erase(id);
    if (const auto files = m_files.find(id); files != m_files.end()) {
        stopChecking(files->second);
        m_files.erase(files);
    }
    m_unshowable.remove(id);
    m_inView.removeIf([&](const EntrySummary& entry) { return entry.id == id; });
    if (m_selected == id)
        m_selected = 0;
    next();
}

void RowContents::clear()
{
    ++m_reading;
    stopDecoding();
    for (auto& [id, files] : m_files)
        stopChecking(files);
    m_files.clear();
    m_thumbnails.clear();
    m_unshowable.clear();
    m_inView.clear();
    m_selected = 0;
}

// What was not used for the longest time goes first, but never what can be seen.
void RowContents::trim()
{
    const auto oldest = [this](auto& kept) {
        auto found = kept.end();
        for (auto one = kept.begin(); one != kept.end(); ++one) {
            if (one->first != m_selected && !isInView(one->first) && (found == kept.end() || one->second.used < found->second.used))
                found = one;
        }
        return found;
    };
    qint64 bytes = 0;
    for (const auto& [id, thumbnail] : m_thumbnails)
        bytes += bytesOf(thumbnail.picture);
    while (bytes > m_pictureLimit) {
        const auto thumbnail = oldest(m_thumbnails);
        if (thumbnail == m_thumbnails.end())
            break;
        bytes -= bytesOf(thumbnail->second.picture);
        m_thumbnails.erase(thumbnail);
    }
    while (m_files.size() > mostFileRows) {
        const auto files = oldest(m_files);
        if (files == m_files.end())
            break;
        stopChecking(files->second);
        m_files.erase(files);
    }
}

} // namespace clip::app
