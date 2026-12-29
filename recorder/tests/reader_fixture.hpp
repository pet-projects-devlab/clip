#pragma once

#include "history_fixture.hpp"
#include "kgui_source.hpp"
#include "offer.hpp"
#include "reader.hpp"

namespace clip::test {

// Notes what the reader does and saves what it takes in a history, as clip will.
class ReadingNotes : public recorder::ReadingListener {
public:
    void readingBegins(const QByteArray& fingerprint, handover::Stage stage, QDeadlineTimer deadline, bool) override
    {
        fingerprints << fingerprint;
        stages << stage;
        limits << deadline.remainingTime();
    }
    void readSoFar(const NewEntry& entry) override { soFar = entry; }
    void programsKnown(const QStringList& ids) override { programs << ids; }
    Ended readingEnds(handover::ReadingResult result, const std::optional<NewEntry>& entry, bool isOnlyIfNew) override
    {
        results << result;
        if (!entry)
            return {};
        entries << *entry;
        onlyIfNew << isOnlyIfNew;
        REQUIRE(store->add(*entry));
        return {static_cast<quint64>(entries.size())};
    }
    void problem(handover::ProblemKind kind) override { problems << kind; }

    QList<EntrySummary> listed() const { return test::listed(*store); }
    qsizetype found(const QString& words) const
    {
        Query query;
        query.words = words;
        return test::listed(*store, query).size();
    }
    // The newest one, as it is in the history.
    Entry newest() const
    {
        const QList<EntrySummary> all = listed();
        REQUIRE_FALSE(all.isEmpty());
        return valueOf(store->entry(all.first().id));
    }

    QByteArrayList fingerprints;
    QList<handover::Stage> stages;
    QList<qint64> limits;
    std::optional<NewEntry> soFar;
    QList<handover::ReadingResult> results;
    QList<NewEntry> entries;
    QList<bool> onlyIfNew;
    QList<handover::ProblemKind> problems;
    QList<QStringList> programs;

private:
    HistoryFile m_file;

public:
    std::unique_ptr<HistoryStore> store = m_file.open();
};

// A clipboard that answers as the test wants it.
class MadeClipboard : public recorder::ClipboardSource {
public:
    struct Answer {
        QByteArray name;
        QByteArray data;
        recorder::Outcome outcome = recorder::Outcome::Complete;
    };

    void copy(const QList<Answer>& answers, const recorder::Change& change = {})
    {
        content = answers;
        reportChange(change);
    }
    // As when the program that has copied closes.
    void empty()
    {
        content.clear();
        reportChange({.emptied = true});
    }
    void catchUp() override
    {
        if (whileCatchingUp)
            std::exchange(whileCatchingUp, {})();
    }

    recorder::Offer offer() override
    {
        QList<QByteArray> names;
        for (const Answer& answer : std::as_const(content))
            names << answer.name;
        return {offerOutcome, names};
    }
    recorder::Content read(const QByteArray& name, qint64 maxBytes, QDeadlineTimer) override
    {
        requests << name;
        const auto answer = std::ranges::find(content, name, &Answer::name);
        REQUIRE(answer != content.end());
        recorder::Content result = answer->data.size() > maxBytes ? recorder::Content{recorder::Outcome::TooLarge, {}} : recorder::Content{answer->outcome, answer->data};
        if (whileReading) {
            std::exchange(whileReading, {})();
            result.mayBeNext = mayBeNext;
        }
        return result;
    }

    QList<Answer> content;
    recorder::Outcome offerOutcome = recorder::Outcome::Complete;
    QByteArrayList requests;
    std::function<void()> whileReading;
    bool mayBeNext = false; // what was read when something happened meanwhile
    std::function<void()> whileCatchingUp;
};

class MadeReading : public ReadingNotes {
public:
    enum Start { Now, Later }; // the reader begins

    explicit MadeReading(Start when = Now)
    {
        if (when == Later)
            return;
        reader.setRules({.areRefillsRead = true});
        reader.begin({});
    }
    // The number of the copy that is on the clipboard, 0 for none.
    quint64 present() { return presentCopy().copy; }
    recorder::PresentCopy presentCopy()
    {
        std::optional<recorder::PresentCopy> answer;
        reader.askCurrent([&](const recorder::PresentCopy& present) { answer = present; });
        REQUIRE(eventually([&] { return answer.has_value(); }));
        return *answer;
    }

    MadeClipboard clipboard;
    recorder::Reader reader{clipboard, *this};
};

// The reader on the test display.
class DisplayReading : public ReadingNotes {
public:
    DisplayReading() // what another test has left on the display is not read
    {
        reader.setRules({.areRefillsRead = true});
        reader.begin({.paused = true});
        reader.setPaused(false);
    }
    // Waits until what was offered last has been read, whatever came of it.
    void wait(int count)
    {
        REQUIRE(eventually([&] { return results.size() >= count; }, 20'000));
        QTest::qWait(100); // nothing more follows
        CHECK(results.size() == count);
    }

    recorder::KguiSource source;
    recorder::Reader reader{source, *this};
};

inline QByteArrayList names(const QList<Format>& formats)
{
    QByteArrayList result;
    for (const Format& format : formats)
        result << format.name;
    return result;
}

} // namespace clip::test

template <>
struct Catch::StringMaker<clip::handover::ReadingResult> {
    static std::string convert(clip::handover::ReadingResult result) { return "ReadingResult " + std::to_string(static_cast<int>(result)); }
};
template <>
struct Catch::StringMaker<clip::handover::ProblemKind> {
    static std::string convert(clip::handover::ProblemKind kind) { return "ProblemKind " + std::to_string(static_cast<int>(kind)); }
};
template <>
struct Catch::StringMaker<clip::recorder::Outcome> {
    static std::string convert(clip::recorder::Outcome outcome) { return "Outcome " + std::to_string(static_cast<int>(outcome)); }
};
