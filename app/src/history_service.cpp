#include "history_service.hpp"

#include <QFileInfo>
#include <QThread>

#include <algorithm>

namespace clip::app {

namespace {

constexpr int pageSize = 100;
constexpr int pinnedPageSize = 1'000;
constexpr int hideBlock = 5'000;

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

// Whether the numbers of the entries begin again.
bool isNew(const Result<Opening>& opening)
{
    return opening && (opening.value().damagedFile || opening.value().isEmptied);
}

qint64 bytesOf(const QString& path)
{
    qint64 bytes = 0;
    for (const char* suffix : {"", "-wal", "-shm"})
        bytes += QFileInfo(path + QLatin1StringView(suffix)).size();
    return bytes;
}

Result<Overview> readOverview(HistoryStore& store, const QString& path)
{
    const Result<HistoryStore::Waiting> waiting = store.waiting();
    if (!waiting)
        return waiting.error();
    const Result<qint64> total = store.count({}), pinned = store.pinnedBytes();
    if (!total || !pinned)
        return total ? pinned.error() : total.error();
    return Overview{waiting.value(), total.value(), bytesOf(path), pinned.value()};
}

Result<Counts> readCounts(HistoryStore& store, const Query& query, const QString& path)
{
    const Result<qint64> found = store.count(query);
    if (!found)
        return found.error();
    const Result<qint64> total = store.count({});
    if (!total)
        return total.error();
    return Counts{found.value(), total.value(), bytesOf(path)};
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

namespace {

// Replacing or rewriting a history behind a link would replace the link and leave the entries.
QString withoutLink(const QString& path)
{
    const QString target = QFileInfo(path).isSymLink() ? QFileInfo(path).canonicalFilePath() : QString();
    return target.isEmpty() ? path : target;
}

} // namespace

HistoryService::HistoryService(QString path, QObject* parent)
    : QObject(parent), m_path(withoutLink(path)), m_thread(QThread::create([this] { work(); }))
{
    m_idle.setSingleShot(true);
    m_idle.setInterval(60'000);
    connect(&m_idle, &QTimer::timeout, this, &HistoryService::rewriteNow);
    m_rewriteAgain.setSingleShot(true);
    m_rewriteAgain.setInterval(5'000);
    connect(&m_rewriteAgain, &QTimer::timeout, this, &HistoryService::rewriteNow);
    m_erase.setSingleShot(true);
    connect(&m_erase, &QTimer::timeout, this, &HistoryService::erasePiece);
    m_lastRequest.start();
    m_lastWish.start();
    m_thread->start();
}

HistoryService::~HistoryService()
{
    m_rewriteStop.request_stop();
    m_eraseStop.request_stop();
    {
        const std::scoped_lock lock(m_mutex);
        m_ending = true;
        std::erase_if(m_jobs, [](const Job& job) { return job.lane != Lane::Change && job.lane != Lane::Hide; });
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
    m_eraseStop.request_stop();
    if (m_erase.isActive() && !m_hasEraseFailed)
        m_erase.start(m_eraseBeginMs);
    m_lastRequest.start();
    if (sender == Sender::User) {
        m_lastWish.start();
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
        if (isNew(result))
            ++m_newHistories;
        if (context && callback)
            callback(result);
        historyOpened(result);
    }, [this, work = std::move(work)]() -> Result<Opening> {
        ++m_storeNumber;
        const Result<Opening> result = work();
        if (isNew(result))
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

void HistoryService::historyOpened(const Result<Opening>& result)
{
    m_waiting = {};
    m_erase.stop();
    m_hasEraseFailed = false;
    m_wasAnewStopped = false;
    m_isRewriteWanted = false;
    emit opened(result);
    if (result)
        askOverview();
}

void HistoryService::startEmpty(QObject* context, Callback<Opening> callback)
{
    const auto reason = std::make_shared<std::optional<StoreError>>();
    askToOpen(this, [reason, context = QPointer(context), callback = std::move(callback)](const Result<Opening>& result) {
        if (context && callback)
            callback(*reason ? Result<Opening>(**reason) : result);
    }, [this, reason]() -> Result<Opening> {
        m_store.reset();
        Result<HistoryStore::Opened> opened = HistoryStore::startEmpty(m_path);
        const bool isEmptied = opened.ok();
        if (!isEmptied) {
            *reason = opened.error();
            opened = HistoryStore::open(m_path);
            if (!opened)
                return opened.error();
        }
        m_store = std::move(opened.value().store);
        return Opening{opened.value().damagedFile, isEmptied};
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
    ask<void>(Lane::Change, context, std::move(callback), [=, this, known = m_newHistories]() -> Result<void> {
        if (known != m_newHistoriesMade)
            return StoreError::NotFound;
        return m_store ? m_store->setPinned(id, pinned) : StoreError::Failed;
    });
}

void HistoryService::remove(const QList<qint64>& ids, QObject* context, Callback<qint64> callback)
{
    ask<qint64>(Lane::Change, context, std::move(callback), [=, this, known = m_newHistories]() -> Result<qint64> {
        if (known != m_newHistoriesMade)
            return StoreError::NotFound;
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
    askOverview();
}

void HistoryService::outdated(const KeepRules& rules, qint64 nowMs, QObject* context, Callback<qint64> callback)
{
    ask<qint64>(Lane::Other, context, std::move(callback), [=, this]() -> Result<qint64> {
        const auto entries = m_store ? m_store->outdated(rules, nowMs) : StoreError::Failed;
        return entries ? Result<qint64>(entries.value().size()) : entries.error();
    });
}

void HistoryService::inRange(const HistoryStore::Range& range, QObject* context, Callback<qint64> callback)
{
    ask<qint64>(Lane::Other, context, std::move(callback), [=, this]() -> Result<qint64> {
        const auto entries = m_store ? m_store->inRange(range) : StoreError::Failed;
        return entries ? Result<qint64>(entries.value().size()) : entries.error();
    });
}

void HistoryService::applyLimits(const KeepRules& rules, qint64 nowMs, QObject* context, Callback<qint64> callback, Sender sender)
{
    hide([=](HistoryStore& store) { return store.outdated(rules, nowMs); }, HistoryStore::Reason::Limit, context, std::move(callback), sender);
}

void HistoryService::clear(const HistoryStore::Range& range, QObject* context, Callback<qint64> callback)
{
    hide([=](HistoryStore& store) { return store.inRange(range); }, HistoryStore::Reason::Clearing, context, std::move(callback), Sender::User);
}

struct HistoryService::Hiding {
    HistoryStore::Reason reason;
    std::function<void(const Result<qint64>&)> deliver; // from the store's thread
    quint64 storeNumber = 0;
    QList<HistoryStore::EntryAt> entries;
    qsizetype done = 0;
    qint64 hidden = 0;
};

void HistoryService::hide(std::function<Result<QList<HistoryStore::EntryAt>>(HistoryStore&)> choose, HistoryStore::Reason reason,
                          QObject* context, Callback<qint64> callback, Sender sender)
{
    touch(sender);
    ++m_waitingChanges;
    auto deliver = [this, context = QPointer(context), callback = std::move(callback)](const Result<qint64>& result) {
        if (context && callback)
            callback(result);
        if (--m_waitingChanges == 0)
            emit changesDone();
    };
    auto hiding = std::make_shared<Hiding>();
    hiding->reason = reason;
    hiding->deliver = [this, deliver = std::move(deliver)](const Result<qint64>& result) {
        QMetaObject::invokeMethod(this, [deliver, result] { deliver(result); }, Qt::QueuedConnection);
    };
    const std::optional<StoreError> failure = m_nextFailures.isEmpty() ? std::nullopt : std::optional(m_nextFailures.takeFirst());
    post(Lane::Hide, this, [this, failure, hiding = std::move(hiding), choose = std::move(choose)] {
        auto entries = failure ? *failure : m_store ? choose(*m_store) : StoreError::Failed;
        if (!entries) {
            hiding->deliver(entries.error());
            return;
        }
        hiding->storeNumber = m_storeNumber;
        hiding->entries = std::move(entries.value());
        hideNext(hiding);
    });
}

void HistoryService::hideNext(const std::shared_ptr<Hiding>& hiding)
{
    // Another history holds nothing of what was chosen.
    if (hiding->done >= hiding->entries.size() || hiding->storeNumber != m_storeNumber || !m_store) {
        hiding->deliver(hiding->hidden);
        return;
    }
    post(Lane::Hide, this, [this, hiding] {
        if (hiding->storeNumber == m_storeNumber && m_store) {
            const Result<int> hidden = m_store->hide(hiding->entries.mid(hiding->done, hideBlock), hiding->reason);
            if (!hidden) {
                hiding->deliver(hidden.error());
                return;
            }
            hiding->hidden += hidden.value();
            hiding->done += hideBlock;
            if (hidden.value() > 0) {
                QMetaObject::invokeMethod(this, [this] {
                    emit entriesHidden();
                    askOverview();
                }, Qt::QueuedConnection);
            }
        }
        hideNext(hiding);
    });
}

void HistoryService::askOverview()
{
    if (std::exchange(m_isOverviewAsked, true)) {
        m_isOverviewOutdated = true;
        return;
    }
    // Without touch(): asked after each copy, it would else hold up the erasing.
    post(Lane::Rows, this, [this] {
        const Result<Overview> overview = m_store ? readOverview(*m_store, m_path) : StoreError::Failed;
        QMetaObject::invokeMethod(this, [this, overview] {
            m_isOverviewAsked = false;
            if (std::exchange(m_isOverviewOutdated, false))
                askOverview();
            if (!overview) {
                emit overviewFailed(overview.error());
                return;
            }
            const bool isNewClearing = overview.value().waiting.cleared > m_waiting.cleared;
            take(overview.value());
            // Begun already, unless nothing was known to wait. A new clearing does not wait for the pause of what waited before.
            if (!m_isErasing && (isNewClearing || !m_erase.isActive()) && (m_waiting.entries > 0 || m_waiting.isCleanUpLeft))
                eraseLater(m_waiting.cleared > 0 ? 0 : std::max(0, m_eraseBeginMs - static_cast<int>(m_lastRequest.elapsed())));
        }, Qt::QueuedConnection);
    });
}

void HistoryService::take(const Overview& overview)
{
    m_waiting = overview.waiting;
    m_isRewriteWanted = m_isRewriteWanted || m_waiting.cleared > 0;
    emit waitingChanged(overview);
}

void HistoryService::eraseLater(int ms)
{
    m_erase.start(ms);
}

void HistoryService::erasePiece()
{
    if (m_isErasing)
        return;
    m_isErasing = true;
    // For a clearing it also has the advantage that it takes the cleared texts out first of all.
    const bool isAnewWorth = m_waiting.isMuch && (m_waiting.cleared == 0 ? m_lastRequest.elapsed() >= m_eraseAnewMs : m_waiting.cleared > 200);
    const bool isAnew = isAnewWorth && (!m_wasAnewStopped || m_lastWish.elapsed() >= m_idle.interval());
    m_eraseStop = std::stop_source();
    post(Lane::Erase, this, [this, isAnew, entries = m_pieceSize, failure = m_eraseFailure, stop = m_eraseStop.get_token()] {
        QElapsedTimer clock;
        clock.start();
        const Result<Overview> result = [&]() -> Result<Overview> {
            if (failure || !m_store)
                return failure.value_or(StoreError::Failed);
            if (isAnew) {
                if (const Result<void> done = m_store->eraseTexts(stop); !done)
                    return done.error();
            } else if (const auto left = m_store->eraseSome(entries, stop); !left) {
                return left.error();
            }
            return readOverview(*m_store, m_path);
        }();
        QMetaObject::invokeMethod(this, [this, result, ms = clock.elapsed(), isAnew, stop] {
            pieceDone(result, ms, isAnew, stop.stop_requested());
        }, Qt::QueuedConnection);
    });
}

void HistoryService::pieceDone(const Result<Overview>& result, qint64 ms, bool isAnew, bool isStopped)
{
    m_isErasing = false;
    if (isAnew)
        m_wasAnewStopped = !result && result.error() == StoreError::Interrupted;
    if (!result) {
        if (result.error() == StoreError::Interrupted) {
            if (!isAnew)
                m_pieceSize = std::max(1, m_pieceSize / 2);
            eraseLater(m_eraseBeginMs);
            return;
        }
        m_hasEraseFailed = true;
        eraseLater(m_eraseAgainMs);
        // Only the cleaning up waits for another program that reads the history: nothing to report.
        if (m_waiting.entries > 0 || result.error() != StoreError::Busy)
            emit eraseFailed(result.error());
        return;
    }
    m_hasEraseFailed = false;
    if (!isAnew && !isStopped && ms < 1'000)
        m_pieceSize = std::min(1'000, m_pieceSize * 2);
    take(result.value());
    if (m_waiting.entries > 0 || m_waiting.isCleanUpLeft)
        eraseLater(isStopped ? m_eraseBeginMs : m_waiting.cleared > 0 || isAnew ? 0 : static_cast<int>(std::min<qint64>(ms, 2'000)));
    else if (std::exchange(m_isRewriteWanted, false) || m_isTimeToRewrite)
        rewriteNow();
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

void HistoryService::programCounts(QObject* context, Callback<QList<HistoryStore::ProgramCount>> callback)
{
    ask<QList<HistoryStore::ProgramCount>>(Lane::Other, context, std::move(callback), [this]() -> Result<QList<HistoryStore::ProgramCount>> {
        return m_store ? m_store->programCounts() : StoreError::Failed;
    }, Sender::Recorder);
}

void HistoryService::setIdleTime(int ms, int againMs)
{
    m_idle.setInterval(ms);
    m_rewriteAgain.setInterval(againMs);
}

void HistoryService::setErasePace(int beginMs, int anewMs, int againMs)
{
    m_eraseBeginMs = beginMs;
    m_eraseAnewMs = anewMs;
    m_eraseAgainMs = againMs;
}

void HistoryService::occupy(std::function<void(HistoryStore*)> action)
{
    touch();
    post(Lane::Other, this, [this, action = std::move(action)] { action(m_store.get()); });
}

void HistoryService::rewriteNow()
{
    m_isTimeToRewrite = true;
    if (m_waiting.entries > 0 || m_waiting.isCleanUpLeft)
        return; // it comes after the last piece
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
