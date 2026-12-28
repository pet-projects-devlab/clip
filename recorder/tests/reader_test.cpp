#include "reader_fixture.hpp"

#include <catch2/generators/catch_generators.hpp>

#include <QElapsedTimer>

#include <atomic>
#include <thread>

using namespace clip;
using namespace clip::handover;
using namespace clip::recorder;
using namespace clip::test;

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
    Reader reader(clipboard, notes, {}, [isOver](const QByteArray& uri) {
        while (uri.endsWith("dead") && !*isOver)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        return FileDetails{uri, false, 5, 7};
    });
    reader.setRules({});
    reader.begin({});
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
        {"empty mark", {Outcome::Empty, Outcome::Complete, Outcome::Complete}, "", {ReadingResult::KeptOut}, 0, {}},
        {"empty formatting", {Outcome::Complete, Outcome::Complete, Outcome::Empty}, "", {ReadingResult::Taken}, 1, {}},
        {"everything empty", {Outcome::Complete, Outcome::Empty, Outcome::Empty}, "", {ReadingResult::Failed}, 0, {ProblemKind::NoAnswer}},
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

TEST_CASE("Empty text beside other formats")
{
    MadeReading reading;
    reading.clipboard.copy({{"text/plain", "", Outcome::Empty}, {"image/bmp", "BM"}});
    CHECK(reading.results == QList<ReadingResult>{ReadingResult::Taken});
    CHECK(reading.newest().summary.type == EntryType::Image);
    reading.clipboard.copy({{"text/plain", "", Outcome::Empty}, {"text/html", "<b>words</b>"}});
    CHECK(reading.newest().summary.title == u"words");
    CHECK(reading.problems.isEmpty());
}

TEST_CASE("Text made from formatting with a zero byte at its end")
{
    MadeReading reading;
    const QByteArray html = "<p>Договор № 45</p>" + QByteArray(1, '\0');
    reading.clipboard.copy({{"text/html", html}});
    CHECK(names(reading.newest().formats) == QByteArrayList{"text/html", "text/plain;charset=utf-8"});
    CHECK(reading.newest().formats.value(0).data == html);
    CHECK(reading.newest().formats.value(1).data.toHex(' ') == QByteArray("Договор № 45").toHex(' '));
    CHECK(reading.newest().summary.title == u"Договор № 45");
}

TEST_CASE("Long beginning without words")
{
    MadeReading reading;
    const QByteArray html = "<style>" + QByteArray(1'100'000, 'x') + "</style><b>words</b>";
    reading.clipboard.copy({{"text/html", html}});
    CHECK(reading.results == QList<ReadingResult>{ReadingResult::Taken});
    CHECK(reading.entries.value(0).formats.value(0).data == html);
}

TEST_CASE("Endless list of files")
{
    MadeReading reading;
    reading.clipboard.copy({{"text/uri-list", QByteArray("a:\n").repeated(500'001)}});
    CHECK(reading.entries.isEmpty());
    CHECK(reading.problems == QList<ProblemKind>{ProblemKind::TooLarge});
}

TEST_CASE("Pause that comes before the first reading")
{
    MadeReading reading;
    reading.clipboard.content = {{"text/plain", "private"}};
    reading.reader.setPaused(true);
    reading.reader.begin({});
    CHECK(reading.clipboard.requests.isEmpty());
}

TEST_CASE("Refill names the original program")
{
    const Program first{"first", "First"}, second{"second", "Second"};
    MadeReading reading;
    QStringList order; // what was asked for, in the order of time
    const auto copied = [&](const std::optional<Program>& program) {
        Change change;
        change.findProgram = [&, program](FirstReport) {
            for (const QByteArray& name : std::as_const(reading.clipboard.requests))
                order << QString::fromUtf8(name);
            order << "program";
            return FoundProgram{program, {}};
        };
        return change;
    };
    const auto programOf = [&](const QString& title) {
        const EntrySummary entry = reading.newest().summary;
        CHECK(entry.title == title);
        return entry.program;
    };

    reading.clipboard.copy({{"text/plain", "", Outcome::Empty}}, copied(first));
    CHECK(reading.results == QList<ReadingResult>{ReadingResult::Failed});
    reading.clipboard.copy({{"application/x-kde-onlyReplaceEmpty", ""}, {"text/plain", "text"}}, copied(second));
    CHECK(programOf("text") == first);
    CHECK(order.count("program") == 1); // the refill's own is not even asked for

    reading.clipboard.copy({{"text/plain", "", Outcome::Empty}}, copied({}));
    reading.clipboard.copy({{"application/x-kde-onlyReplaceEmpty", ""}, {"text/plain", "unknown"}}, copied(second));
    CHECK_FALSE(programOf("unknown"));

    // One that fills in the program itself.
    Change known;
    known.program = first;
    reading.clipboard.copy({{"text/plain", "", Outcome::Empty}}, known);
    known.program = second;
    reading.clipboard.copy({{"application/x-kde-onlyReplaceEmpty", ""}, {"text/plain", "again"}}, known);
    CHECK(programOf("again") == first);

    // Asked once, after the text and before the formatting, which may take long.
    const auto orderOf = [&](const QList<MadeClipboard::Answer>& answers) {
        order.clear();
        reading.clipboard.requests.clear();
        reading.clipboard.copy(answers, copied(second));
        return order;
    };
    CHECK(orderOf({{"text/plain", "a"}, {"text/html", "<b>a"}}) == QStringList{"text/plain", "program"});
    CHECK(programOf("a") == second);
    CHECK(orderOf({{"text/uri-list", "file:///a"}, {"text/html", "<b>a"}}) == QStringList{"text/uri-list", "program"});
    CHECK(orderOf({{"image/png", "picture"}, {"text/html", "<b>a"}}) == QStringList{"image/png", "program"});
    CHECK(orderOf({{"text/html", "<b>only"}}) == QStringList{"text/html", "program"});
    CHECK(programOf("only") == second);
    CHECK(orderOf({{"x-kde-passwordManagerHint", "secret"}, {"text/plain", "hunter2"}}).isEmpty());
}

// A desktop can tell anew what is there, as GNOME does after its lock screen.
TEST_CASE("Present content is reported again")
{
    MadeReading reading;
    const QList<MadeClipboard::Answer> text{{"text/plain", "text"}}, other{{"text/plain", "other"}, {"a/b", ""}};
    const Change present{.present = true};
    const auto requests = [&] { return std::exchange(reading.clipboard.requests, {}).size(); };

    SECTION("What was read is read once more, and clip compares it")
    {
        reading.clipboard.copy(text);
        reading.clipboard.copy(text, present);
        CHECK(requests() == 2);
        CHECK(reading.onlyIfNew == QList<bool>{false, true});
    }
    SECTION("What was kept out stays out")
    {
        reading.clipboard.copy({{"text/plain", "text"}, {"x-kde-passwordManagerHint", "secret"}});
        CHECK(requests() == 1);
        reading.clipboard.copy(reading.clipboard.content, present);
        CHECK(requests() == 0);
        reading.clipboard.copy(other, present);
        CHECK(requests() == 1);
    }
    SECTION("What could not be read is not tried again")
    {
        reading.clipboard.copy({{"text/plain", {}, Outcome::NoAnswer}});
        CHECK(requests() == 1);
        reading.clipboard.copy(text, present);
        CHECK(requests() == 0);
        CHECK(reading.problems.size() == 1);
    }
    SECTION("What was copied during a pause stays out")
    {
        reading.reader.setPaused(true);
        reading.clipboard.copy(text);
        reading.reader.setPaused(false);
        reading.clipboard.copy(text, present);
        CHECK(requests() == 0);
        reading.clipboard.copy(text);
        CHECK(requests() == 1);
    }
    SECTION("What clip knows from an earlier recorder counts for the first report")
    {
        Welcome known;
        known.keptOut = true;
        reading.reader.begin(known);
        reading.clipboard.copy(text, present);
        CHECK(requests() == 0);
    }
    SECTION("A refill is never taken")
    {
        reading.clipboard.copy({{"text/plain", {}, Outcome::Empty}});
        CHECK(requests() == 1);
        reading.clipboard.copy(text, {.changes = 2, .refill = true, .present = true});
        CHECK(requests() == 0);
        reading.clipboard.copy(text, {.refill = true}); // what has failed is over
        CHECK(requests() == 0);
        reading.clipboard.copy(text, present);
        CHECK(requests() == 0);
    }
    SECTION("It is no copy in a loop")
    {
        for (int i = 0; i < 30; ++i)
            reading.clipboard.copy(text, present);
        CHECK(reading.problems.isEmpty());
    }
}

TEST_CASE("Which copy is on the clipboard")
{
    using Content = QList<MadeClipboard::Answer>;
    const Content text{{"text/plain", "text"}}, other{{"text/plain", "other"}}, silent{{"text/plain", {}, Outcome::NoAnswer}},
        password{{"text/plain", "hunter2"}, {"x-kde-passwordManagerHint", "secret"}},
        refill{{"application/x-kde-onlyReplaceEmpty", ""}, {"text/plain", "text"}};
    struct Row {
        std::string name;
        std::function<void(MadeReading&)> then; // after the copy 1
        quint64 expected;
    };
    const QList<Row> rows{
        {"nothing more", [](MadeReading&) {}, 1},
        {"another copy", [&](MadeReading& r) { r.clipboard.copy(other); }, 2},
        {"a pause without a copy", [](MadeReading& r) { r.reader.setPaused(true), r.reader.setPaused(false); }, 1},
        {"copied during a pause", [&](MadeReading& r) { r.reader.setPaused(true), r.clipboard.copy(other); }, 0},
        {"copied during a pause that is over", [&](MadeReading& r) { r.reader.setPaused(true), r.clipboard.copy(other), r.reader.setPaused(false); }, 0},
        {"kept out", [&](MadeReading& r) { r.clipboard.copy(password); }, 0},
        {"no answer", [&](MadeReading& r) { r.clipboard.copy(silent); }, 0},
        {"emptied", [](MadeReading& r) { r.clipboard.empty(); }, 0},
        {"refill after emptying", [&](MadeReading& r) { r.clipboard.empty(), r.clipboard.copy(refill); }, 1},
        {"refill told by the source", [&](MadeReading& r) { r.clipboard.empty(), r.clipboard.copy(text, {.refill = true}); }, 1},
        {"refill with another text",
         [&](MadeReading& r) { r.clipboard.empty(), r.clipboard.copy({{"application/x-kde-onlyReplaceEmpty", ""}, {"text/plain", "an earlier one"}}); }, 0},
        {"refill with a longer text",
         [&](MadeReading& r) { r.clipboard.empty(), r.clipboard.copy({{"application/x-kde-onlyReplaceEmpty", ""}, {"text/plain", "text and more"}}); }, 0},
        // The desktop's history does not keep such a copy and puts an earlier one back.
        {"refill after a copy without plain text",
         [&](MadeReading& r) { r.clipboard.copy({{"text/html", "<b>text</b>"}}), r.clipboard.empty(), r.clipboard.copy(refill); }, 0},
        {"refill without emptying", [&](MadeReading& r) { r.clipboard.copy(refill); }, 0},
        {"refill after more than one change", [&](MadeReading& r) { r.clipboard.empty(), r.clipboard.copy(refill, {.changes = 2}); }, 0},
        {"refill later", [&](MadeReading& r) { r.clipboard.empty(), r.clipboard.copy(password), r.clipboard.copy(refill); }, 0},
        {"refill of a content that did not answer", [&](MadeReading& r) { r.clipboard.copy(silent), r.clipboard.empty(), r.clipboard.copy(refill); }, 2},
        {"refill during a pause",
         [&](MadeReading& r) { r.reader.setPaused(true), r.clipboard.empty(), r.clipboard.copy(refill), r.reader.setPaused(false); }, 0},
        {"emptied during a pause, refill after it",
         [&](MadeReading& r) { r.reader.setPaused(true), r.clipboard.copy(other), r.clipboard.empty(), r.reader.setPaused(false), r.clipboard.copy(refill); }, 0},
        {"another copy during the reading",
         [&](MadeReading& r) { r.clipboard.whileReading = [&] { r.clipboard.copy(other); }, r.clipboard.copy(text); }, 3},
        {"emptied during the reading", [&](MadeReading& r) { r.clipboard.whileReading = [&] { r.clipboard.empty(); }, r.clipboard.copy(text); }, 0},
        {"copied just before the question", [&](MadeReading& r) { r.clipboard.whileCatchingUp = [&] { r.clipboard.copy(other); }; }, 2},
        {"emptied just before the question", [](MadeReading& r) { r.clipboard.whileCatchingUp = [&] { r.clipboard.empty(); }; }, 0},
        {"told anew", [&](MadeReading& r) { r.clipboard.copy(text, {.present = true}); }, 2},
    };
    SECTION("after what has happened since")
    {
        for (const Row& row : rows) {
            INFO(row.name);
            MadeReading reading;
            CHECK(reading.present() == 0);
            reading.clipboard.copy(text);
            REQUIRE(reading.present() == 1);
            row.then(reading);
            CHECK(reading.present() == row.expected);
        }
    }
    SECTION("a refill is read only for a question")
    {
        MadeReading reading;
        reading.clipboard.copy(text);
        for (int i = 0; i < 2; ++i) { // the program that offers the refill can close, too
            reading.clipboard.empty();
            reading.clipboard.requests.clear();
            reading.clipboard.copy(refill);
            QTest::qWait(20);
            CHECK(reading.clipboard.requests.isEmpty());
        }
        CHECK(reading.present() == 1);
        CHECK(reading.clipboard.requests == QByteArrayList{"text/plain"});
        CHECK(reading.present() == 1);
        CHECK(reading.clipboard.requests.size() == 1); // once is enough
        CHECK(reading.entries.size() == 1);
    }
    SECTION("another copy while a refill is compared")
    {
        MadeReading reading;
        reading.clipboard.copy(text);
        reading.clipboard.empty();
        reading.clipboard.copy(refill);
        reading.clipboard.whileReading = [&] { reading.clipboard.copy(other); };
        CHECK(reading.present() == 2);
        CHECK(reading.entries.size() == 2);
    }
    SECTION("a program that copies in a loop")
    {
        MadeReading reading;
        for (int i = 0; i < 30; ++i)
            reading.clipboard.copy(text);
        // The answer waits until the last one has been read.
        const quint64 last = reading.present();
        const qsizetype read = reading.entries.size();
        CHECK(last == static_cast<quint64>(read));
        reading.clipboard.copy(other); // the reading may have caused it, so it is passed over
        CHECK(reading.present() == 0);
        CHECK(reading.entries.size() == read);
    }
    SECTION("a question during a reading")
    {
        MadeReading reading;
        std::optional<quint64> answer;
        reading.clipboard.whileReading = [&] {
            reading.reader.askCurrent([&](const PresentCopy& present) { answer = present.copy; });
            QCoreApplication::processEvents();
            CHECK_FALSE(answer);
        };
        reading.clipboard.copy(text);
        CHECK(eventually([&] { return answer == quint64(1); }));
    }
    SECTION("after a restart of the recorder")
    {
        MadeReading reading;
        reading.clipboard.content = text;
        Welcome known;
        known.keptOut = GENERATE(true, false);
        reading.reader.begin(known);
        CHECK(reading.present() == (known.keptOut ? 0 : 1));
    }
}
