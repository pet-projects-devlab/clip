#include "reader_fixture.hpp"

#include <catch2/generators/catch_generators.hpp>

#include <QElapsedTimer>

#include <atomic>
#include <thread>

using namespace clip;
using namespace clip::handover;
using namespace clip::recorder;
using namespace clip::test;

namespace {

// A clipboard that answers as the test wants it.
class MadeClipboard : public ClipboardSource {
public:
    struct Answer {
        QByteArray name;
        QByteArray data;
        Outcome outcome = Outcome::Complete;
    };

    void copy(const QList<Answer>& answers, const Change& change = {})
    {
        content = answers;
        reportChange(change);
    }

    Offer offer() override
    {
        QList<QByteArray> names;
        for (const Answer& answer : std::as_const(content))
            names << answer.name;
        return {offerOutcome, names};
    }
    Content read(const QByteArray& name, qint64 maxBytes, QDeadlineTimer) override
    {
        requests << name;
        const auto answer = std::ranges::find(content, name, &Answer::name);
        REQUIRE(answer != content.end());
        const Content result = answer->data.size() > maxBytes ? Content{Outcome::TooLarge, {}} : Content{answer->outcome, answer->data};
        if (whileReading)
            std::exchange(whileReading, {})();
        return result;
    }

    QList<Answer> content;
    Outcome offerOutcome = Outcome::Complete;
    QByteArrayList requests;
    std::function<void()> whileReading;
};

class MadeReading : public ReadingNotes {
public:
    MadeClipboard clipboard;
    Reader reader{clipboard, *this};
};

} // namespace

TEST_CASE("One plain text is taken")
{
    MadeReading reading;
    reading.clipboard.copy({{"text/plain", "\xc4\xee\xe3\xee\xe2\xee\xf0"}, {"TEXT/plain;charset=UTF-8", "Договор"}, {"UTF8_STRING", "Договор"}});
    CHECK(reading.clipboard.requests == QByteArrayList{"TEXT/plain;charset=UTF-8"});
    CHECK((reading.newest().formats == QList<Format>{{"TEXT/plain;charset=UTF-8", "Договор"}}));

    // Without that name the one without encoding, and only then others.
    reading.clipboard.copy({{"text/plain;charset=windows-1251", "\xe0"}, {"text/plain", "а"}});
    CHECK(names(reading.newest().formats) == QByteArrayList{"text/plain"});
    reading.clipboard.copy({{"text/plain;charset=windows-1251", "\xe0"}, {"text/plain;format=flowed", "б"}});
    CHECK(names(reading.newest().formats) == QByteArrayList{"text/plain;format=flowed"});
}

TEST_CASE("File details that do not arrive")
{
    // A file system that does not answer until the test is over.
    const auto isOver = std::make_shared<std::atomic<bool>>(false);
    MadeClipboard clipboard;
    ReadingNotes notes;
    const Reader reader(clipboard, notes, {}, [isOver](const QByteArray& uri) {
        while (uri.endsWith("dead") && !*isOver)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        return FileDetails{uri, false, 5, 7};
    });
    QElapsedTimer clock;
    clock.start();
    clipboard.copy({{"text/uri-list", "file:///a\r\nfile:///net/dead\r\n"}});
    CHECK(clock.elapsed() < 2'000);
    const QList<FileDetails> expected{{"file:///a", false, 5, 7}, {"file:///net/dead", {}, {}, {}}};
    CHECK((notes.newest().files == expected));
    *isOver = true;
}

TEST_CASE("Each outcome of a reading")
{
    using Results = QList<ReadingResult>;
    const auto [name, outcome, mark, results, entries, problems] = GENERATE_COPY(table<std::string, QList<Outcome>, QByteArray, Results, int, QList<ProblemKind>>({
        // Outcomes of the mark, the plain text and the HTML.
        {"text and formatting", {Outcome::Complete, Outcome::Complete, Outcome::Complete}, "public", {ReadingResult::Taken}, 1, {}},
        {"secret", {Outcome::Complete, Outcome::Complete, Outcome::Complete}, "secret\n", {ReadingResult::KeptOut}, 0, {}},
        {"mark without answer", {Outcome::NoAnswer, Outcome::Complete, Outcome::Complete}, "", {ReadingResult::KeptOut}, 0, {}},
        {"mark gone", {Outcome::Gone, Outcome::Complete, Outcome::Complete}, "", {ReadingResult::KeptOut}, 0, {}},
        {"endless mark", {Outcome::TooLarge, Outcome::Complete, Outcome::Complete}, "", {ReadingResult::KeptOut}, 0, {}},
        {"text without answer", {Outcome::Complete, Outcome::NoAnswer, Outcome::Complete}, "", {ReadingResult::Failed}, 0, {ProblemKind::NoAnswer}},
        {"text gone", {Outcome::Complete, Outcome::Gone, Outcome::Complete}, "", {ReadingResult::Failed}, 0, {ProblemKind::NoAnswer}},
        {"text too large", {Outcome::Complete, Outcome::TooLarge, Outcome::Complete}, "", {ReadingResult::Nothing}, 0, {ProblemKind::TooLarge}},
        {"formatting without answer", {Outcome::Complete, Outcome::Complete, Outcome::NoAnswer}, "", {ReadingResult::Taken}, 1, {}},
        {"formatting gone", {Outcome::Complete, Outcome::Complete, Outcome::Gone}, "", {ReadingResult::Taken}, 1, {}},
        {"formatting too large", {Outcome::Complete, Outcome::Complete, Outcome::TooLarge}, "", {ReadingResult::Taken}, 1, {ProblemKind::FormattingLeftOut}},
    }));
    INFO(name);
    MadeReading reading;
    Change change;
    change.program = Program{"org.kde.kate", "Kate"};
    reading.clipboard.copy({{"text/plain", "text", outcome[1]}, {"text/html", "<b>text</b>", outcome[2]}, {"x-kde-passwordManagerHint", mark, outcome[0]}}, change);
    CHECK(reading.results == results);
    CHECK(reading.problems == problems);
    CHECK(reading.clipboard.requests.first() == "x-kde-passwordManagerHint");
    if (results.first() == ReadingResult::KeptOut)
        CHECK(reading.clipboard.requests.size() == 1);
    REQUIRE(reading.entries.size() == entries);
    if (entries > 0) {
        CHECK((reading.entries.first().program == change.program));
        CHECK(reading.entries.first().formats.size() == (outcome[2] == Outcome::Complete ? 2 : 1));
    }
}

TEST_CASE("Content that changes during a reading")
{
    MadeReading reading;
    reading.clipboard.whileReading = [&] { reading.clipboard.copy({{"text/plain", "second"}}); };
    reading.clipboard.copy({{"text/plain", "first"}});
    CHECK(eventually([&] { return reading.results.size() == 2; }));
    CHECK(reading.listed().size() == 2);
    CHECK(reading.newest().summary.title == u"second");
}
