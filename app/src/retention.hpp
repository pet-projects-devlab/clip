#pragma once

#include "history_service.hpp"
#include "recording.hpp"
#include "settings.hpp"

#include <QDeadlineTimer>
#include <QTimer>

#include <functional>
#include <memory>
#include <optional>
#include <stop_token>

class QThread;

namespace clip::app {

// Applies the limits that the user has set, clears what they do not want to keep, and knows how far that is.
class Retention : public QObject {
    Q_OBJECT
public:
    struct Times {
        std::function<qint64()> wallMs = {};  // the time of day; empty means the system's
        std::function<qint64()> awakeMs = {}; // a clock that nobody sets and that goes on during sleep
        int everyMs = 600'000;                // between two checks, and until the first one
        int restMs = 3'600'000;               // for the rules of age after a jump of the clock, and how far that has to be
        std::function<qint64()> bytes = {};   // of the history; empty means the real ones
    };

    // Without a recording, only `clip-sample` does that, there are no copies that wait.
    Retention(HistoryService& service, Recording* recording, Settings& settings, Times times);
    Retention(HistoryService& service, Recording* recording, Settings& settings) : Retention(service, recording, settings, Times()) {}
    ~Retention() override;

    Settings& settings() { return m_settings; }
    HistoryService& service() { return m_service; }
    qint64 nowMs() const { return m_times.wallMs(); }

    // Limits that the user has agreed to. They are kept, and applied at once.
    void setKeepRules(const KeepRules& rules);
    // Deletes the entries of this time, except pinned ones.
    void clear(const HistoryStore::Range& range);
    // Pinned entries and kept damaged histories too.
    void deleteAll();
    QStringList keptFiles() const; // the damaged histories
    // Whether it could be counted what a new limit would delete. If not, the limit is not set.
    void reportCounting(std::optional<StoreError> error);

    // The latest numbers, unless the history is not open.
    const std::optional<Overview>& overview() const { return m_overview; }
    // Why the history is not open, or cannot be used because it is damaged.
    std::optional<StoreError> trouble() const { return m_trouble; }
    // Why the last clearing, or the deletion of everything, has failed.
    std::optional<StoreError> clearingTrouble() const { return m_clearingTrouble; }
    std::optional<StoreError> countingTrouble() const { return m_countingTrouble; }
    std::optional<StoreError> deletingTrouble() const { return m_deletingTrouble; }
    void forgetTroubles();
    // Why hidden entries cannot be erased at the moment.
    std::optional<StoreError> erasingTrouble() const { return m_erasingTrouble; }
    bool isDeletingAll() const { return m_isDeletingAll; }
    bool isOverwriting() const { return m_overwriting != nullptr; }
    // Why a replaced history is still on the disk. The next check tries again.
    std::optional<StoreError> overwritingTrouble() const { return m_overwritingTrouble; }
    // Since the start, those of entries that were there before too.
    qint64 savedCopies() const { return m_savedCopies; }

    // The size of a history that has become large and has no limit, until it is dismissed.
    std::optional<qint64> largeSize() const { return m_largeSize; }
    void largeSizeSeen();
    void dismissLargeSize();

signals:
    void changed(); // anything of the above
    void aboutToDeleteAll();

private:
    void check();
    void apply(const KeepRules& rules);
    void opened(const Result<Opening>& opening);
    void overviewCame(const Overview& overview);
    void overwriteOld();

    HistoryService& m_service;
    const QPointer<Recording> m_recording;
    Settings& m_settings;
    Times m_times;
    QTimer m_check;
    QTimer m_numbers; // after a copy
    qint64 m_lastWallMs = 0;
    qint64 m_lastAwakeMs = 0;
    std::optional<qint64> m_restsUntil; // of the clock that nobody sets
    bool m_isSizeWanted = false;        // by a check

    std::optional<Overview> m_overview;
    std::optional<StoreError> m_trouble;
    std::optional<StoreError> m_clearingTrouble;
    std::optional<StoreError> m_countingTrouble;
    std::optional<StoreError> m_deletingTrouble;
    std::optional<StoreError> m_erasingTrouble;
    std::optional<qint64> m_largeSize;
    bool m_isDeletingAll = false;
    qint64 m_savedCopies = 0;
    std::optional<StoreError> m_overwritingTrouble;
    std::stop_source m_stop;
    std::unique_ptr<QThread> m_overwriting;
};

} // namespace clip::app
