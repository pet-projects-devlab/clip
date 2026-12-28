#include "retention.hpp"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QThread>

#include <cstdlib>
#include <ctime>

namespace clip::app {

namespace {

constexpr qint64 largeBytes = 1'000'000'000;

qint64 awakeMs()
{
    timespec now {};
    ::clock_gettime(CLOCK_BOOTTIME, &now);
    return now.tv_sec * 1'000LL + now.tv_nsec / 1'000'000;
}

} // namespace

Retention::Retention(HistoryService& service, Recording* recording, Settings& settings, Times times)
    : m_service(service), m_recording(recording), m_settings(settings), m_times(std::move(times))
{
    if (!m_times.wallMs)
        m_times.wallMs = &QDateTime::currentMSecsSinceEpoch;
    if (!m_times.awakeMs)
        m_times.awakeMs = &awakeMs;
    m_lastWallMs = m_times.wallMs();
    m_lastAwakeMs = m_times.awakeMs();
    m_check.setInterval(m_times.everyMs);
    connect(&m_check, &QTimer::timeout, this, &Retention::check);
    m_check.start();
    m_numbers.setSingleShot(true);
    m_numbers.setInterval(1'000);
    connect(&m_numbers, &QTimer::timeout, &m_service, &HistoryService::askOverview);
    if (m_recording) {
        connect(m_recording, &Recording::saved, this, [this] {
            ++m_savedCopies;
            if (!m_numbers.isActive())
                m_numbers.start();
        });
    }
    connect(&m_service, &HistoryService::opened, this, &Retention::opened);
    connect(&m_service, &HistoryService::waitingChanged, this, &Retention::overviewCame);
    connect(&m_service, &HistoryService::overviewFailed, this, [this](StoreError error) {
        if (error != StoreError::Damaged || m_trouble)
            return;
        m_trouble = error;
        emit changed();
    });
    connect(&m_service, &HistoryService::eraseFailed, this, [this](StoreError error) {
        m_erasingTrouble = error;
        emit changed();
    });
}

Retention::~Retention()
{
    m_stop.request_stop();
    if (m_overwriting)
        m_overwriting->wait();
}

void Retention::check()
{
    // Nobody sets the second clock, so a difference comes from somebody who has set the first one.
    const qint64 wall = m_times.wallMs(), awake = m_times.awakeMs();
    if (std::llabs((wall - m_lastWallMs) - (awake - m_lastAwakeMs)) > m_times.restMs)
        m_restsUntil = awake + m_times.restMs;
    else if (m_restsUntil && awake >= *m_restsUntil)
        m_restsUntil.reset();
    m_lastWallMs = wall;
    m_lastAwakeMs = awake;

    KeepRules rules = m_settings.keepRules();
    if (m_restsUntil) {
        rules.days.reset();
        rules.pictureDays.reset();
    }
    if (!m_trouble)
        apply(rules);
    m_isSizeWanted = true;
    m_service.askOverview();
    if (!m_trouble)
        overwriteOld(); // if it has failed before
}

void Retention::apply(const KeepRules& rules)
{
    // A check that fails is repeated by the next one.
    if (rules.days || rules.pictureDays || rules.entries || rules.bytes)
        m_service.applyLimits(rules, m_times.wallMs(), this, {});
}

void Retention::setKeepRules(const KeepRules& rules)
{
    m_settings.setKeepRules(rules);
    if (rules.bytes)
        m_largeSize.reset();
    apply(rules);
    emit changed();
}

void Retention::clear(const HistoryStore::Range& range)
{
    m_clearingTrouble.reset();
    if (m_recording)
        m_recording->forget(range, m_times.wallMs());
    m_service.clear(range, this, [this](const Result<qint64>& result) {
        if (!result)
            m_clearingTrouble = result.error();
        emit changed();
    });
    emit changed();
}

void Retention::deleteAll()
{
    emit aboutToDeleteAll();
    m_deletingTrouble.reset();
    m_clearingTrouble.reset();
    m_isDeletingAll = true;
    if (m_recording) {
        m_recording->forget({}, m_times.wallMs());
        m_recording->awaitHistory();
    }
    m_service.startEmpty(this, [this](const Result<Opening>& result) {
        m_isDeletingAll = false;
        if (!result) {
            m_deletingTrouble = result.error();
        } else {
            m_largeSize.reset();
            m_settings.setSizeTold(0);
        }
        emit changed();
    });
    emit changed();
}

QStringList Retention::keptFiles() const
{
    QStringList result;
    const QFileInfo history(m_service.path());
    for (const QString& name : history.dir().entryList({history.completeBaseName() + QStringLiteral(".damaged-*.db")}, QDir::Files))
        result << name;
    return result;
}

void Retention::reportCounting(std::optional<StoreError> error)
{
    if (std::exchange(m_countingTrouble, error) != error)
        emit changed();
}

void Retention::forgetTroubles()
{
    m_clearingTrouble.reset();
    m_countingTrouble.reset();
    m_deletingTrouble.reset();
}

void Retention::opened(const Result<Opening>& opening)
{
    m_trouble = opening ? std::nullopt : std::optional(opening.error());
    m_overview.reset();
    m_erasingTrouble.reset();
    if (opening)
        overwriteOld();
    emit changed();
}

void Retention::overviewCame(const Overview& overview)
{
    const qint64 before = m_overview ? m_overview->waiting.entries : 0;
    if (overview.waiting.entries < before || overview.waiting.entries == 0)
        m_erasingTrouble.reset();
    m_overview = overview;
    if (std::exchange(m_isSizeWanted, false)) {
        const qint64 bytes = m_times.bytes ? m_times.bytes() : overview.bytes;
        if (!m_settings.keepRules().bytes && bytes >= std::max(largeBytes, 2 * m_settings.sizeTold()))
            m_largeSize = bytes;
    }
    emit changed();
}

void Retention::largeSizeSeen()
{
    if (!m_largeSize)
        return;
    qint64 reached = largeBytes;
    while (2 * reached <= *m_largeSize)
        reached *= 2;
    if (reached != m_settings.sizeTold())
        m_settings.setSizeTold(reached);
}

void Retention::dismissLargeSize()
{
    largeSizeSeen();
    m_largeSize.reset();
    emit changed();
}

void Retention::overwriteOld()
{
    // In the middle of a deletion the history itself has such a name, and may still get its own back.
    if (m_overwriting || m_isDeletingAll)
        return;
    const QStringList files = HistoryStore::replacedFiles(m_service.path());
    if (files.isEmpty()) {
        if (std::exchange(m_overwritingTrouble, {}))
            emit changed();
        return;
    }
    // In a thread of its own, so that copies are saved meanwhile.
    const auto trouble = std::make_shared<std::optional<StoreError>>();
    m_overwriting.reset(QThread::create([files, trouble, stop = m_stop.get_token()] {
        for (const QString& file : files) {
            if (const Result<void> done = HistoryStore::overwrite(file, stop); !done && done.error() != StoreError::Interrupted)
                *trouble = done.error();
        }
    }));
    connect(m_overwriting.get(), &QThread::finished, this, [this, trouble] {
        m_overwriting->wait();
        m_overwriting.release()->deleteLater();
        m_overwritingTrouble = *trouble;
        if (!*trouble)
            overwriteOld(); // everything may have been deleted once more meanwhile
        emit changed();
    });
    m_overwriting->start();
}

} // namespace clip::app
