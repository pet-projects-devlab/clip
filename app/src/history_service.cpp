#include "history_service.hpp"

#include <QFileInfo>
#include <QThread>

#include <algorithm>

namespace clip::app {

namespace {

constexpr int pageSize = 100;
constexpr int pinnedPageSize = 1'000;

Result<ListPage> readPage(HistoryStore& store, const Query& query, Cursor cursor, std::optional<qint64> downTo)
{
    ListPage page;
    const bool othersNow = !query.pinnedOnly && (!cursor.started || cursor.pinnedDone);
    cursor.started = true;
    if (!cursor.pinnedDone) {
        Query pinned = query;
        pinned.pinnedOnly = true;
        Result<QList<EntrySummary>> entries = store.page(pinned, pinnedPageSize, cursor.pinnedBefore);
        if (!entries)
            return entries.error();
        page.pinned = std::move(entries.value());
        cursor.pinnedCount += static_cast<int>(page.pinned.size());
        cursor.pinnedDone = page.pinned.size() < pinnedPageSize;
        if (!page.pinned.isEmpty())
            cursor.pinnedBefore = page.pinned.last().position;
    }
    if (query.pinnedOnly)
        cursor.othersDone = true;

    while (othersNow && !cursor.othersDone) {
        // The store has no filter for "not pinned". So many entries hold a full page of others for certain, unless
        // more are pinned than one page holds.
        const int limit = downTo ? 1'000 : pageSize + std::min(cursor.pinnedCount, pinnedPageSize);
        const Result<QList<EntrySummary>> entries = store.page(query, limit, cursor.othersBefore);
        if (!entries)
            return entries.error();
        cursor.othersDone = entries.value().size() < limit;
        for (const EntrySummary& entry : entries.value()) {
            if (!downTo && page.others.size() == pageSize) {
                cursor.othersDone = false;
                break;
            }
            if (!entry.pinned)
                page.others << entry;
            cursor.othersBefore = entry.position;
        }
        if (!downTo || (cursor.othersBefore && *cursor.othersBefore <= *downTo))
            break;
    }
    if (!cursor.pinnedDone || !cursor.othersDone)
        page.next = cursor;
    return page;
}

Result<Counts> readCounts(HistoryStore& store, const Query& query, const QString& path)
{
    const Result<qint64> found = store.count(query);
    if (!found)
        return found.error();
    const Result<qint64> total = store.count({});
    if (!total)
        return total.error();
    qint64 bytes = 0;
    for (const char* suffix : {"", "-wal", "-shm"})
        bytes += QFileInfo(path + QLatin1StringView(suffix)).size();
    return Counts{found.value(), total.value(), bytes};
}

Result<News> readNews(HistoryStore& store, const Query& query, const QString& path)
{
    News news;
    Query pinned = query;
    pinned.pinnedOnly = true;
    Result<QList<EntrySummary>> entries = store.page(pinned, News::size);
    if (!entries)
        return entries.error();
    news.pinned = std::move(entries.value());
    std::optional<qint64> before;
    for (bool isDone = query.pinnedOnly; !isDone;) {
        constexpr int limit = 2 * News::size; // pinned ones are among them
        entries = store.page(query, limit, before);
        if (!entries)
            return entries.error();
        isDone = entries.value().size() < limit;
        for (const EntrySummary& entry : entries.value()) {
            before = entry.position;
            if (!entry.pinned && news.others.size() < News::size)
                news.others << entry;
        }
        isDone = isDone || news.others.size() == News::size;
    }
    const Result<Counts> counts = readCounts(store, query, path);
    if (!counts)
        return counts.error();
    news.counts = counts.value();
    return news;
}

} // namespace

QByteArray pictureOf(const Entry& entry)
{
    const auto picture = std::ranges::find_if(entry.formats, [](const Format& format) { return format.name.toLower().startsWith("image/"); });
    return picture == entry.formats.end() ? QByteArray() : picture->data;
}

HistoryService::HistoryService(QString path, QObject* parent)
    : QObject(parent), m_path(std::move(path)), m_thread(QThread::create([this] { work(); }))
{
    m_idle.setSingleShot(true);
    m_idle.setInterval(60'000);
    connect(&m_idle, &QTimer::timeout, this, &HistoryService::rewriteNow);
    m_rewriteAgain.setSingleShot(true);
    m_rewriteAgain.setInterval(5'000);
    connect(&m_rewriteAgain, &QTimer::timeout, this, &HistoryService::rewriteNow);
    m_thread->start();
}

HistoryService::~HistoryService()
{
    m_rewriteStop.request_stop();
    {
        const std::scoped_lock lock(m_mutex);
        m_ending = true;
        std::erase_if(m_jobs, [](const Job& job) { return job.lane != Lane::Change; });
    }
    m_wake.notify_one();
    m_thread->wait();
}

void HistoryService::work()
{
    while (true) {
        Job job;
        {
            std::unique_lock lock(m_mutex);
            m_wake.wait(lock, [this] { return m_ending || !m_jobs.empty(); });
            if (m_jobs.empty())
                break;
            // The most important one; among equals the oldest.
            const auto next = std::ranges::min_element(m_jobs, {}, &Job::lane);
            job = std::move(*next);
            m_jobs.erase(next);
        }
        job.run();
    }
    m_store.reset();
}

void HistoryService::post(Lane lane, const QObject* context, std::function<void()> run)
{
    {
        const std::scoped_lock lock(m_mutex);
        m_jobs.push_back({lane, context, std::move(run)});
    }
    m_wake.notify_one();
}

void HistoryService::touch(Sender sender)
{
    m_rewriteStop.request_stop();
    if (sender == Sender::User) {
        m_isTimeToRewrite = false;
        m_rewriteAgain.stop();
        m_idle.start();
    } else if (m_isTimeToRewrite) {
        m_rewriteAgain.start();
    }
}

quint64 HistoryService::generation(Lane lane, const QObject* context) const
{
    const auto found = m_generations.find({context, lane});
    return found == m_generations.end() ? 0 : found->second;
}

void HistoryService::dropWaiting(Lane lane, const QObject* context)
{
    const auto [generation, isNew] = m_generations.try_emplace({context, lane});
    ++generation->second;
    if (isNew && context != this) // which outlives its members by a moment
        connect(context, &QObject::destroyed, this, [this, key = generation->first] { m_generations.erase(key); });
    std::deque<Job> dropped; // destroyed after the lock is gone
    const std::scoped_lock lock(m_mutex);
    const auto rest = std::ranges::stable_partition(m_jobs, [&](const Job& job) { return job.lane != lane || job.context != context; });
    std::ranges::move(rest, std::back_inserter(dropped));
    m_jobs.erase(rest.begin(), rest.end());
}

void HistoryService::drop(const QObject* context)
{
    dropWaiting(Lane::Search, context);
    dropWaiting(Lane::Preview, context);
}

template <class T, class Work>
void HistoryService::ask(Lane lane, QObject* context, Callback<T> callback, Work work, Sender sender)
{
    touch(sender);
    const bool isChange = lane == Lane::Change || lane == Lane::Copy;
    const bool canBeOutdated = lane == Lane::Preview || lane == Lane::Search;
    m_waitingChanges += isChange ? 1 : 0;
    const quint64 number = canBeOutdated ? generation(lane, context) : 0;
    auto deliver = [=, this, context = QPointer(context), callback = std::move(callback)](const Result<T>& result) {
        if (sender == Sender::User)
            m_idle.start();
        if (context && callback && (!canBeOutdated || number == generation(lane, context)))
            callback(result);
        if (isChange && --m_waitingChanges == 0)
            emit changesDone();
    };
    // The callback comes back to this thread together with the result, and is also destroyed here.
    const std::optional<StoreError> failure = m_nextFailures.isEmpty() ? std::nullopt : std::optional(m_nextFailures.takeFirst());
    post(lane, context, [this, failure, deliver = std::move(deliver), work = std::move(work)]() mutable {
        Result<T> result = failure ? Result<T>(*failure) : work();
        QMetaObject::invokeMethod(
            this, [deliver = std::move(deliver), result = std::move(result)] { deliver(result); }, Qt::QueuedConnection);
    });
}

template <class Work>
void HistoryService::askToOpen(QObject* context, Callback<Opening> callback, Work work)
{
    ask<Opening>(Lane::Change, this, [this, context = QPointer(context), callback = std::move(callback)](const Result<Opening>& result) {
        m_lastOpening = result;
        if (result && result.value().damagedFile)
            ++m_newHistories;
        if (context && callback)
            callback(result);
        emit opened(result);
    }, [this, work = std::move(work)]() -> Result<Opening> {
        const Result<Opening> result = work();
        if (result && result.value().damagedFile)
            ++m_newHistoriesMade;
        return result;
    });
}

void HistoryService::open(QObject* context, Callback<Opening> callback)
{
    askToOpen(context, std::move(callback), [this]() -> Result<Opening> {
        m_store.reset();
        Result<HistoryStore::Opened> opened = HistoryStore::open(m_path);
        if (!opened)
            return opened.error();
        m_store = std::move(opened.value().store);
        return Opening{opened.value().damagedFile};
    });
}

void HistoryService::replaceDamaged(QObject* context, Callback<Opening> callback)
{
    askToOpen(context, std::move(callback), [this]() -> Result<Opening> {
        m_store.reset(); // its connection must be gone first
        Result<HistoryStore::Opened> opened = HistoryStore::replaceDamaged(m_path);
        if (!opened)
            return opened.error();
        m_store = std::move(opened.value().store);
        return Opening{opened.value().damagedFile};
    });
}

void HistoryService::list(const Query& query, const Cursor& cursor, QObject* context, Callback<ListPage> callback,
                          std::optional<qint64> downTo, Sender sender)
{
    if (!cursor.started)
        dropWaiting(Lane::Search, context);
    ask<ListPage>(Lane::Search, context, std::move(callback), [=, this]() -> Result<ListPage> {
        return m_store ? readPage(*m_store, query, cursor, downTo) : StoreError::Failed;
    }, sender);
}

void HistoryService::count(const Query& query, QObject* context, Callback<Counts> callback, Sender sender)
{
    ask<Counts>(Lane::Search, context, std::move(callback), [=, this]() -> Result<Counts> {
        return m_store ? readCounts(*m_store, query, m_path) : StoreError::Failed;
    }, sender);
}

void HistoryService::news(const Query& query, QObject* context, Callback<News> callback)
{
    ask<News>(Lane::Search, context, std::move(callback), [=, this]() -> Result<News> {
        return m_store ? readNews(*m_store, query, m_path) : StoreError::Failed;
    }, Sender::Recorder);
}

void HistoryService::read(qint64 id, QObject* context, Callback<Entry> callback, Sender sender)
{
    dropWaiting(Lane::Preview, context);
    ask<Entry>(Lane::Preview, context, std::move(callback), [=, this]() -> Result<Entry> {
        return m_store ? m_store->entry(id) : StoreError::Failed;
    }, sender);
}

void HistoryService::rowContents(qint64 id, QObject* context, Callback<RowSource> callback)
{
    ask<RowSource>(Lane::Rows, context, std::move(callback), [=, this]() -> Result<RowSource> {
        const Result<Entry> entry = m_store ? m_store->entry(id) : StoreError::Failed;
        if (!entry)
            return entry.error();
        return RowSource{pictureOf(entry.value()), entry.value().files.first(std::min<qsizetype>(entry.value().files.size(), RowSource::mostFiles))};
    }, Sender::Recorder);
}

void HistoryService::copySource(qint64 id, QObject* context, Callback<Entry> callback)
{
    ask<Entry>(Lane::Copy, context, std::move(callback), [=, this, known = m_newHistories]() -> Result<Entry> {
        if (known != m_newHistoriesMade)
            return StoreError::NotFound;
        return m_store ? m_store->entry(id) : StoreError::Failed;
    });
}

void HistoryService::setPinned(qint64 id, bool pinned, QObject* context, Callback<void> callback)
{
    ask<void>(Lane::Change, context, std::move(callback), [=, this]() -> Result<void> {
        return m_store ? m_store->setPinned(id, pinned) : StoreError::Failed;
    });
}

void HistoryService::remove(const QList<qint64>& ids, QObject* context, Callback<qint64> callback)
{
    ask<qint64>(Lane::Change, context, std::move(callback), [=, this]() -> Result<qint64> {
        return m_store ? m_store->remove(ids) : StoreError::Failed;
    });
}

void HistoryService::restore(const QList<qint64>& deletions, QObject* context, Callback<int> callback)
{
    ask<int>(Lane::Change, context, std::move(callback), [=, this]() -> Result<int> {
        if (!m_store)
            return StoreError::Failed;
        int restored = 0;
        for (const qint64 deletion : deletions) {
            const Result<int> result = m_store->restore(deletion);
            if (!result)
                return result.error();
            restored += result.value();
        }
        return restored;
    });
}

void HistoryService::erase(const QList<qint64>& deletions, QObject* context, Callback<void> callback)
{
    ask<void>(Lane::Change, context, std::move(callback), [=, this]() -> Result<void> {
        Result<void> all;
        for (const qint64 deletion : deletions) {
            const Result<void> result = m_store ? m_store->erase(deletion) : StoreError::Failed;
            if (!result)
                all = result;
        }
        return all;
    });
}

void HistoryService::add(const NewEntry& copy, QObject* context, Callback<qint64> callback)
{
    ask<qint64>(Lane::Change, context, std::move(callback), [=, this]() -> Result<qint64> {
        return m_store ? m_store->add(copy) : StoreError::Failed;
    }, Sender::Recorder);
}

void HistoryService::newest(QObject* context, Callback<std::optional<Entry>> callback)
{
    ask<std::optional<Entry>>(Lane::Change, context, std::move(callback), [this]() -> Result<std::optional<Entry>> {
        if (!m_store)
            return StoreError::Failed;
        const Result<QList<EntrySummary>> page = m_store->page({}, 1);
        if (!page)
            return page.error();
        if (page.value().isEmpty())
            return std::optional<Entry>();
        Result<Entry> entry = m_store->entry(page.value().first().id);
        if (!entry)
            return entry.error();
        return std::optional(std::move(entry.value()));
    }, Sender::Recorder);
}

void HistoryService::programs(QObject* context, Callback<QList<Program>> callback)
{
    ask<QList<Program>>(Lane::Other, context, std::move(callback), [this]() -> Result<QList<Program>> {
        return m_store ? m_store->programs() : StoreError::Failed;
    });
}

void HistoryService::setIdleTime(int ms, int againMs)
{
    m_idle.setInterval(ms);
    m_rewriteAgain.setInterval(againMs);
}

void HistoryService::occupy(std::function<void(HistoryStore*)> action)
{
    touch();
    post(Lane::Other, this, [this, action = std::move(action)] { action(m_store.get()); });
}

void HistoryService::rewriteNow()
{
    m_isTimeToRewrite = true;
    // Its own source, so that only what is asked for from now on stops this rewrite.
    m_rewriteStop = std::stop_source();
    post(Lane::Rewrite, this, [this, stop = m_rewriteStop.get_token()] {
        if (!m_store || stop.stop_requested())
            return;
        // If it fails, it stays due, and the next idle time tries again.
        const Result<void> result = m_store->rewrite(stop);
        if (result || result.error() != StoreError::Interrupted) {
            QMetaObject::invokeMethod(this, [this, stop] {
                if (!stop.stop_requested())
                    m_isTimeToRewrite = false;
            }, Qt::QueuedConnection);
        }
    });
}

} // namespace clip::app
