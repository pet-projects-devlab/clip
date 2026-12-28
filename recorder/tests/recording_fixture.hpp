#pragma once

#include "offer.hpp"
#include "recording.hpp"

#include <QTemporaryDir>

#include <semaphore>

#include <signal.h>

namespace clip::test {

// The part of clip that records, on a real history and with the real clip-recorder.
class ClipRecording {
public:
    enum Start { Now, Later };

    explicit ClipRecording(Start when = Now, const QString& runtime = {})
    {
        // Each has a runtime folder of its own, so no recorder of another test finds this one.
        qputenv("XDG_RUNTIME_DIR", QFile::encodeName(runtime.isEmpty() ? m_runtime.path() : runtime));
        settings.recorder = QStringLiteral(CLIP_RECORDER);
        settings.adoptMs = 0;
        settings.saveAgainMs = 300;
        if (when == Now)
            start();
    }
    ~ClipRecording() { stop(); }

    // Returns when the recorder has looked at the clipboard for the first time.
    void start()
    {
        create();
        service->open(service.get(), {});
        REQUIRE(eventually([&] { return isReady; }, 10'000));
    }
    void create()
    {
        service = std::make_unique<app::HistoryService>(file.path());
        recording = std::make_unique<app::Recording>(*service, [this] { return isWindowVisible; }, settings);
        QObject::connect(recording.get(), &app::Recording::received, recording.get(), [this](const handover::Message& message) {
            if (const auto* done = std::get_if<handover::ReadingDone>(&message))
                results << done->result;
            if (const auto* problem = std::get_if<handover::Problem>(&message))
                problems << problem->kind;
            if (std::holds_alternative<handover::Reading>(message))
                ++readings;
            if (const auto* naming = std::get_if<handover::Naming>(&message))
                namings << naming->isWorking;
            if (const auto* copy = std::get_if<handover::Copy>(&message))
                copies << copy->entry;
            if (const auto* state = std::get_if<handover::State>(&message)) {
                lastState = *state;
                isReady = isReady || state->state != handover::RecorderState::NotWorking; // on GNOME it waits for the extension
            }
        });
        recording->setRules(rules);
        recording->start();
    }
    // As if both programs had been killed.
    void stop()
    {
        const qint64 pid = recording ? recording->recorderPid() : 0;
        recording.reset();
        service.reset();
        isReady = false;
        if (pid <= 0)
            return;
        ::kill(static_cast<pid_t>(pid), SIGKILL);
        REQUIRE(eventually([&] { return ::kill(static_cast<pid_t>(pid), 0) != 0; }));
    }

    // Returns when another one has taken its place and has looked at the clipboard.
    void killRecorder()
    {
        isReady = false;
        REQUIRE(recording->recorderPid() > 0);
        REQUIRE(::kill(static_cast<pid_t>(recording->recorderPid()), SIGKILL) == 0);
        REQUIRE(eventually([&] { return isReady; }, 10'000));
        QTest::qWait(300);
    }

    // Waits until what was offered last has been read, whatever came of it, and saved.
    void wait(int count)
    {
        REQUIRE(eventually([&] { return results.size() >= count; }, 20'000));
        REQUIRE(saved());
        QTest::qWait(100); // nothing more follows
        CHECK(results.size() == count);
    }
    [[nodiscard]] bool saved(int ms = 5'000)
    {
        return eventually([&] { return recording->waitingCopies() == 0; }, ms);
    }

    // In the store's thread, while this one waits.
    template <class Action>
    void inStore(Action action) const
    {
        std::binary_semaphore done(0);
        service->occupy([&](HistoryStore* store) {
            action(*store);
            done.release();
        });
        done.acquire();
    }
    QList<EntrySummary> listed(const Query& query = {}) const
    {
        QList<EntrySummary> result;
        inStore([&](HistoryStore& store) { result = valueOf(store.page(query, 2'000)); });
        return result;
    }
    QStringList titles() const
    {
        QStringList result;
        for (const EntrySummary& entry : listed())
            result << entry.title;
        return result;
    }
    qsizetype found(const QString& words) const
    {
        Query query;
        query.words = words;
        return listed(query).size();
    }
    Entry newest() const
    {
        const QList<EntrySummary> all = listed();
        REQUIRE_FALSE(all.isEmpty());
        Entry result;
        inStore([&](HistoryStore& store) { result = valueOf(store.entry(all.first().id)); });
        return result;
    }

    HistoryFile file;
    app::Recording::Settings settings;
    handover::Rules rules;
    bool isWindowVisible = false;
    std::unique_ptr<app::HistoryService> service;
    std::unique_ptr<app::Recording> recording;

    // What the recorder has said.
    bool isReady = false;
    handover::State lastState;
    int readings = 0; // begun, or gone on with
    QList<handover::ReadingResult> results;
    QList<NewEntry> copies;
    QList<handover::ProblemKind> problems;
    QList<bool> namings; // whether it can name programs

private:
    QTemporaryDir m_runtime;
};

} // namespace clip::test
