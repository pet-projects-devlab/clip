#include "excluded_programs.hpp"
#include "format_names.hpp"
#include "kwin.hpp"
#include "played_clip.hpp"
#include "program_fixture.hpp"
#include "reader_fixture.hpp"

#include <catch2/generators/catch_generators.hpp>

#include <QDirIterator>

using namespace clip;
using namespace clip::handover;
using namespace clip::recorder;
using namespace clip::test;

namespace {

const QString secret = QStringLiteral("org.example.secret");
const QStringList refillMarked{"--format", "application/x-kde-onlyReplaceEmpty=1"};
const QByteArray textName = "text/plain;charset=utf-8";

// KWin or the X11 display of the tests, with windows that can be made active.
class Desk {
public:
    explicit Desk(bool isWayland)
    {
        if (isWayland)
            m_kwin.emplace();
        else
            m_x11.emplace();
    }
    void useX11() const // for the programs that are started from now on
    {
        if (m_kwin)
            m_kwin->useX11();
    }
    void useWayland() const
    {
        if (m_kwin)
            m_kwin->useWayland();
    }
    void activate(const QByteArray& id, int ms = 1'000)
    {
        if (m_kwin) {
            m_kwin->activate(id, ms);
        } else {
            m_x11->activate(id);
            QTest::qWait(ms);
        }
    }

private:
    std::optional<KWin> m_kwin;
    std::optional<X11Client> m_x11;
};

// Already recording, with these excluded programs.
class Excluding : public ClipRecording {
public:
    explicit Excluding(const QStringList& excluded) : ClipRecording(Later)
    {
        rules.excluded = excluded;
        start();
    }
    [[nodiscard]] bool resultsAre(const QList<ReadingResult>& expected, int ms = 10'000)
    {
        const bool are = eventually([&] { return results.size() >= expected.size(); }, ms);
        QTest::qWait(300); // nothing more follows
        UNSCOPED_INFO("results: " << Catch::Detail::stringify(results));
        return are && results == expected;
    }
};

bool isInAFile(const QString& folder, const QByteArray& text)
{
    for (QDirIterator all(folder, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories); all.hasNext();) {
        if (bytesOf(all.next()).contains(text))
            return true;
    }
    return false;
}

Change from(const QStringList& possible, bool isKnown = true)
{
    Change change;
    change.findProgram = [=](FirstReport) {
        return FoundProgram{isKnown ? std::optional(Program{possible.first(), possible.first()}) : std::nullopt, possible};
    };
    return change;
}

} // namespace

TEST_CASE("Copy from an excluded program is never read")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desk desk(isWayland);
    const Installed program(secret);
    Excluding reading({secret.toUpper()});
    Offering offer(window(secret, "hunter2"));
    desk.activate(secret.toUtf8());
    offer.copy();
    CHECK(reading.resultsAre({ReadingResult::KeptOut}));
    CHECK(offer.requests() == QByteArrayList{});
    CHECK(reading.titles() == QStringList{});
    CHECK((reading.recording->report() == app::Recording::Report()));
    CHECK_FALSE(isInAFile(reading.file.folder(), "hunter2"));
    CHECK_FALSE(isInAFile(qEnvironmentVariable("XDG_RUNTIME_DIR"), "hunter2"));
}

TEST_CASE("Excluded program closes its window while copying")
{
    const bool isWayland = GENERATE(true, false);
    const bool isBusy = GENERATE(false, true); // with another copy, whose program does not answer
    INFO((isWayland ? "KWin" : "X11") << (isBusy ? ", busy" : ""));
    Desk desk(isWayland);
    const Installed program(secret), another("org.example.other");
    Excluding reading({secret});
    Offering other(window("org.example.other", "text"));
    std::unique_ptr<Offering> slow;
    if (isBusy) {
        desk.activate("org.example.other");
        slow = std::make_unique<Offering>(QStringList{"--text", "slow", "--silent", textName});
        REQUIRE(eventually([&] { return slow->requests().size() == 1; }));
    }
    {
        const Offering closing(window(secret, "unused"));
        desk.activate(secret.toUtf8(), isBusy ? 100 : 700);
    }
    desk.activate("org.example.other", 50);
    // KWin refuses a copy without a key press from a window if there is a newer one. Without a window it takes it, and the active one counts.
    std::unique_ptr<Offering> copy;
    if (isWayland)
        copy = std::make_unique<Offering>(QStringList{"--text", "text"});
    else
        other.copy();
    CHECK(reading.resultsAre(isBusy ? QList{ReadingResult::Failed, ReadingResult::KeptOut} : QList{ReadingResult::KeptOut}));
    CHECK((copy ? *copy : other).requests() == QByteArrayList{});
    CHECK(reading.titles() == QStringList{});
}

TEST_CASE("Copy after leaving an excluded program")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desk desk(isWayland);
    const Installed program(secret), another("org.example.other");
    const Excluding reading({secret});
    Offering other(window("org.example.other", "text"));
    const Offering left(window(secret, "unused"));
    desk.activate(secret.toUtf8());
    desk.activate("org.example.other");
    other.copy();
    CHECK(programOf(reading, "text") == Program(another));
}

TEST_CASE("Copy of unknown source is recorded")
{
    const KWin kwin;
    const Excluding reading({secret});
    QTest::qWait(2'000);
    const Offering offer({"--text", "text"});
    CHECK_FALSE(programOf(reading, "text"));
}

TEST_CASE("Early copy from an excluded program")
{
    SECTION("before the rules")
    {
        MadeReading reading(MadeReading::Later);
        reading.clipboard.copy({{"text/plain", "hunter2"}}, from({secret}));
        reading.reader.setRules({.excluded = {secret}});
        reading.reader.begin({});
        CHECK(reading.clipboard.requests.isEmpty());
        CHECK(reading.entries.isEmpty());
        CHECK(reading.problems.isEmpty());
        CHECK(reading.results == QList<ReadingResult>{ReadingResult::KeptOut});
    }
    SECTION("before KWin has reported a window")
    {
        const KWin display;
        StoppableKWin kwin(secret);
        kwin.stop();
        qputenv("CLIP_TEST_TIMES", qgetenv("CLIP_TEST_TIMES") + ",firstreport=8000");
        Excluding reading({secret});
        Offering offer({"--text", "hunter2"});
        QTest::qWait(500);
        CHECK(reading.results.isEmpty());
        CHECK(offer.requests() == QByteArrayList{});
        kwin.goOn();
        CHECK(reading.resultsAre({ReadingResult::KeptOut}));
        CHECK(offer.requests() == QByteArrayList{});
        CHECK(reading.titles() == QStringList{});
    }
}

TEST_CASE("Program closes while exclusions are in use")
{
    const KWin display;
    StoppableKWin kwin("org.example.other");
    const Excluding reading({secret});
    REQUIRE(kwin.says("reported"));
    for (int i = 1; i <= 5; ++i) {
        const QString text = "text " + QString::number(i);
        const Offering offer({"--window", "org.example.two", "--text", text, "--seconds", "0.05"});
        CHECK(eventually([&] { return reading.titles().value(0) == text; }));
    }
}

TEST_CASE("Program excluded while its copy is read")
{
    struct Case {
        const char* name;
        bool isGivenUp;
        QStringList before; // else the program is looked for only after the text
        QByteArray silent;
    };
    const auto [name, isGivenUp, before, silent] = GENERATE(values<Case>({
        {"nothing could be read", false, {}, "text/plain;charset=utf-8"},
        {"the text was there", false, {"org.example.else"}, "text/html"},
        {"given up with the text", true, {}, "text/html"},
        {"given up, program not known yet", true, {}, "text/plain;charset=utf-8"},
        {"given up, program known", true, {"org.example.else"}, "text/plain;charset=utf-8"},
    }));
    INFO(name);
    Desk desk(false);
    const Installed program("org.example.slow");
    if (isGivenUp)
        qputenv("CLIP_TEST_TIMES", "reading=1500");
    Excluding reading(before);
    qunsetenv("CLIP_TEST_TIMES");
    auto offer = std::make_unique<Offering>(window("org.example.slow", "slow") + QStringList{"--html", "<b>slow", "--silent", silent});
    desk.activate("org.example.slow", 100);
    offer->copy();
    REQUIRE(eventually([&] { return offer->requests().contains(silent); }));
    const QByteArrayList requested = offer->requests();
    const qint64 recorder = reading.recording->recorderPid();
    reading.recording->setRules({.excluded = before + QStringList{"ORG.example.slow"}});
    CHECK(reading.resultsAre({ReadingResult::KeptOut}));
    CHECK(eventually([&] { return reading.recording->recorderPid() > 0 && (reading.recording->recorderPid() != recorder) == isGivenUp; }));
    QTest::qWait(700);
    CHECK(offer->requests() == requested); // the next recorder does not try it either
    CHECK(reading.titles() == QStringList{});
    CHECK((reading.recording->report() == app::Recording::Report()));
    offer.reset();
    QTest::qWait(700);
    const Offering next({"--text", "next"});
    CHECK(eventually([&] { return reading.titles() == QStringList{"next"}; }));
}

TEST_CASE("Program removed from the list")
{
    Desk desk(false);
    const Installed program(secret);
    Excluding reading({secret, "org.example.else"});
    Offering offer(window(secret, "text"));
    desk.activate(secret.toUtf8());
    offer.copy();
    CHECK(reading.resultsAre({ReadingResult::KeptOut}));
    reading.recording->setRules({.excluded = {"org.example.else"}});
    QTest::qWait(200);
    offer.copy();
    CHECK(programOf(reading, "text") == Program(program));
}

TEST_CASE("Smaller limit for a copy")
{
    constexpr qsizetype megabyte = 1024 * 1024;
    MadeReading reading;
    reading.reader.setRules({.maxBytes = 5 * megabyte});
    reading.clipboard.copy({{"image/png", QByteArray(4 * megabyte, 'x')}});
    CHECK(reading.entries.size() == 1);
    reading.clipboard.copy({{"image/png", QByteArray(6 * megabyte, 'x')}});
    CHECK(reading.entries.size() == 1);
    CHECK(reading.problems == QList<ProblemKind>{ProblemKind::TooLarge});
    reading.clipboard.copy({{"text/plain", "text"}, {"text/html", QByteArray(6 * megabyte, 'x')}});
    REQUIRE(reading.entries.size() == 2);
    CHECK(names(reading.entries.last().formats) == QByteArrayList{"text/plain"});
    CHECK(reading.problems.last() == ProblemKind::FormattingLeftOut);

    // It is changed while something is read: that counts for the next one.
    reading.clipboard.whileReading = [&] { reading.reader.setRules({}); };
    reading.clipboard.copy({{"text/plain", "text"}, {"text/html", QByteArray(6 * megabyte, 'x')}});
    CHECK(reading.entries.last().formats.size() == 1);
    reading.clipboard.copy({{"text/plain", "text"}, {"text/html", QByteArray(6 * megabyte, 'x')}});
    CHECK(reading.entries.last().formats.size() == 2);
}

TEST_CASE("Program is known before anything is read")
{
    MadeReading reading;
    QStringList order;
    Change change;
    change.findProgram = [&](FirstReport first) {
        order << (first == FirstReport::Awaited ? "awaited" : "not awaited") << QString::number(reading.clipboard.requests.size());
        return FoundProgram{{}, {"org.example.other", secret}}; // in doubt which of them
    };
    const QList<MadeClipboard::Answer> password{{"text/plain", "hunter2"}, {passwordMark, "secret"}}, text{{"text/plain", "text"}};
    reading.clipboard.copy(text, change);
    CHECK(order == QStringList{"not awaited", "1"});
    CHECK(reading.entries.size() == 1);
    order.clear();
    reading.reader.setRules({.excluded = {secret}, .areRefillsRead = true});
    reading.clipboard.requests.clear();
    SECTION("an excluded one")
    {
        reading.clipboard.copy(text, change);
        CHECK(order == QStringList{"awaited", "0"});
        reading.clipboard.copy(password, change);
        CHECK(reading.clipboard.requests.isEmpty()); // not even the mark
        CHECK(reading.results.last() == ReadingResult::KeptOut);
        CHECK(reading.present() == 0);
        CHECK(reading.programs.last().contains(secret));
        CHECK(reading.clipboard.requests.isEmpty());
        // Told anew by the desktop, which does not know the program then.
        reading.clipboard.copy(password, {.present = true});
        CHECK(reading.clipboard.requests.isEmpty());
        CHECK(reading.entries.size() == 1);
    }
    SECTION("an excluded one that does not name its formats")
    {
        reading.clipboard.offerOutcome = Outcome::NoAnswer;
        reading.clipboard.copy({}, change);
        CHECK(reading.problems.isEmpty());
        CHECK(reading.results.last() == ReadingResult::KeptOut);
        reading.clipboard.copy({}, from({"org.example.other"}));
        CHECK(reading.problems == QList<ProblemKind>{ProblemKind::NoAnswer});
    }
    SECTION("one that the source fills in itself")
    {
        reading.clipboard.copy(text, {.program = Program{"org.example.other", ""}, .possible = {"Org.Example.Secret"}});
        CHECK(reading.clipboard.requests.isEmpty());
        reading.clipboard.copy(text, {.program = Program{secret, ""}});
        CHECK(reading.clipboard.requests.isEmpty());
        reading.clipboard.copy(text, {.program = Program{"org.example.other", ""}, .possible = {"org.example.other"}});
        CHECK(reading.entries.size() == 2);
    }
    SECTION("what is no copy")
    {
        reading.clipboard.copy({{ownMark, "1"}, {"text/plain", "own"}}, change);
        reading.clipboard.copy({{selectionMark, ""}, {"text/plain", "selected"}}, change);
        CHECK(reading.results.sliced(1) == QList<ReadingResult>(2, ReadingResult::NotACopy));
        CHECK(order.isEmpty());
        CHECK(reading.present() == 0);
    }
}

TEST_CASE("Refill of an excluded copy stays out")
{
    using Content = QList<MadeClipboard::Answer>;
    const Content password{{"text/plain", "hunter2"}}, klippers{{refillMark, ""}, {"text/plain", "hunter2"}}, text{{"text/plain", "text"}},
        closed{{"text/plain", "", Outcome::Empty}};
    const Change other = from({"org.example.other"});
    MadeReading reading;
    const Rules rules{.excluded = {secret}, .areRefillsRead = true};
    reading.reader.setRules({.areRefillsRead = true});
    const auto isUntouched = [&] { return reading.clipboard.requests.isEmpty() && reading.entries.isEmpty(); };
    const bool isBySource = GENERATE(false, true); // GNOME's, which is always of the last content

    SECTION("the program has closed")
    {
        reading.reader.setRules(rules);
        reading.clipboard.copy(password, from({secret}));
        reading.clipboard.empty();
        reading.clipboard.copy(isBySource ? password : klippers, {.refill = isBySource});
        CHECK(reading.present() == 0);
        CHECK(isUntouched());
    }
    SECTION("its copy could not be read, and then it is excluded")
    {
        reading.clipboard.copy(closed, from({secret}));
        CHECK(reading.results == QList<ReadingResult>{ReadingResult::Failed});
        reading.clipboard.empty();
        reading.reader.setRules(rules);
        reading.clipboard.requests.clear();
        reading.clipboard.copy(isBySource ? password : klippers, {.refill = isBySource});
        CHECK(reading.present() == 0);
        CHECK(isUntouched());
    }
    SECTION("its copy was read, and then it is excluded")
    {
        reading.clipboard.copy(password, from({secret}));
        reading.reader.setRules(rules);
        reading.clipboard.empty();
        reading.clipboard.requests.clear();
        reading.clipboard.copy(isBySource ? password : klippers, {.refill = isBySource});
        const PresentCopy present = reading.presentCopy();
        CHECK((present.copy == 0 && present.isRefillUnread));
        CHECK(reading.clipboard.requests.isEmpty());
    }
}

TEST_CASE("Refill with an earlier copy stays out")
{
    // Klipper does not keep every copy. When one that it has not kept goes, it puts back an earlier one.
    using Content = QList<MadeClipboard::Answer>;
    const Content password{{"text/plain", "hunter2"}}, klippers{{refillMark, ""}, {"text/plain", "hunter2"}}, text{{"text/plain", "hunter3"}},
        closed{{"text/plain", "", Outcome::Empty}};
    const Change other = from({"org.example.other"});
    MadeReading reading(MadeReading::Later);
    reading.reader.setRules({.excluded = {"org.example.else"}, .areRefillsRead = true});
    reading.reader.begin({});
    const auto [name, isKeptOut, happens] = GENERATE_COPY(table<std::string, bool, std::function<void(MadeReading&)>>({
        {"excluded copy", true, [=](MadeReading& reading) { reading.reader.setRules({.excluded = {"org.example.else", secret}, .areRefillsRead = true}); reading.clipboard.copy(password, from({secret})); }},
        {"excluded only after it", true, [=](MadeReading& reading) { reading.clipboard.copy(password, from({secret})), reading.reader.setRules({.excluded = {"org.example.else", secret}, .areRefillsRead = true}); }},
        {"in the life of an earlier recorder", true, [](MadeReading& reading) { reading.reader.setRules({.excluded = {"org.example.else"}}); }},
        {"and clip still thinks otherwise", true, [=](MadeReading& reading) { reading.clipboard.copy(password, from({"org.example.else"})), reading.reader.setRules({.excluded = {"org.example.else"}, .areRefillsRead = true}); }},
        {"copied during a pause", true, [=](MadeReading& reading) { reading.reader.setPaused(true), reading.clipboard.copy(password, other), reading.reader.setPaused(false); }},
        {"over before its turn came", true, [=](MadeReading& reading) {
            reading.clipboard.whileReading = [=, &reading] { reading.clipboard.copy(password, from({"org.example.else"})), reading.clipboard.copy(text, other); };
            reading.clipboard.copy(text, other);
            QTest::qWait(20);
        }},
        {"nothing copied during a pause", false, [=](MadeReading& reading) { reading.reader.setPaused(true), reading.reader.setPaused(false); }},
        {"another one over before its turn came", false, [=](MadeReading& reading) {
            reading.clipboard.whileReading = [=, &reading] { reading.clipboard.copy(password, other), reading.clipboard.copy(text, other); };
            reading.clipboard.copy(text, other);
            QTest::qWait(20);
        }},
        {"nothing excluded", false, [=](MadeReading& reading) { reading.clipboard.copy(password, other); }},
        {"a program removed", false, [](MadeReading& reading) { reading.reader.setRules({.areRefillsRead = true}); }},
    }));
    INFO(name);
    happens(reading);
    const auto entries = reading.entries.size();

    SECTION("after a copy that could not be read")
    {
        reading.clipboard.copy(closed, other);
        CHECK(reading.problems == QList<ProblemKind>{ProblemKind::NoAnswer}); // so the loss is told
        reading.clipboard.empty();
        reading.clipboard.requests.clear();
        reading.clipboard.copy(klippers);
        CHECK(reading.entries.size() == entries + (isKeptOut ? 0 : 1));
        CHECK(reading.clipboard.requests.isEmpty() == isKeptOut);
        if (isKeptOut)
            CHECK(reading.present() == 0);
        CHECK(reading.clipboard.requests.isEmpty() == isKeptOut);
    }
    SECTION("when somebody asks which copy is there")
    {
        reading.clipboard.copy(text, other);
        reading.clipboard.empty();
        reading.clipboard.requests.clear();
        reading.clipboard.copy(klippers);
        for (int i = 0; i < 2; ++i) {
            const PresentCopy present = reading.presentCopy();
            CHECK(present.copy == 0);
            CHECK(present.isRefillUnread == isKeptOut);
        }
        CHECK(reading.clipboard.requests.isEmpty() == isKeptOut);
        reading.clipboard.copy(text, other);
        CHECK(reading.presentCopy().copy == static_cast<quint64>(entries + 2));
        CHECK_FALSE(reading.presentCopy().isRefillUnread);
    }
}

TEST_CASE("Refill that the recorder finds at its start")
{
    MadeReading reading(MadeReading::Later);
    const bool areRead = GENERATE(false, true);
    reading.reader.setRules({.excluded = {secret}, .areRefillsRead = areRead});
    reading.clipboard.copy({{refillMark, ""}, {"text/plain", "hunter2"}}, {.present = true});
    reading.reader.begin({});
    const PresentCopy present = reading.presentCopy();
    CHECK(present.copy == 0);
    CHECK(present.isRefillUnread == !areRead); // so that "paste without formatting" can say why it refuses
    CHECK(reading.clipboard.requests.isEmpty());
    CHECK(reading.entries.isEmpty());
}

TEST_CASE("Early copy that nobody looked at")
{
    // Klipper can have kept it, and puts it back later.
    using Content = QList<MadeClipboard::Answer>;
    const Content password{{"text/plain", "hunter2"}}, klippers{{refillMark, ""}, {"text/plain", "hunter2"}}, text{{"text/plain", "text"}},
        closed{{"text/plain", "", Outcome::Empty}};
    const Change other = from({"org.example.other"});
    const auto [name, first, isPaused, isKeptOut] = GENERATE_COPY(table<std::string, Change, bool, bool>({
        {"of an excluded program", from({secret}), false, true},
        {"of another program", other, false, false},
        {"during a pause", other, true, true},
    }));
    const bool isClosed = GENERATE(false, true);
    INFO(name << (isClosed ? ", closed" : ""));
    MadeReading reading(MadeReading::Later);
    reading.clipboard.copy(password, first);
    if (isClosed)
        reading.clipboard.empty();
    reading.clipboard.copy(text, other);
    reading.reader.setRules({.excluded = {secret}, .areRefillsRead = true});
    reading.reader.begin({.paused = isPaused});
    reading.reader.setPaused(false);
    reading.clipboard.copy(closed, other);
    reading.clipboard.empty();
    reading.clipboard.requests.clear();
    reading.clipboard.copy(klippers);
    CHECK(reading.clipboard.requests.isEmpty() == isKeptOut);
}

TEST_CASE("Excluded program copies while another copy is read")
{
    // X11 asks whoever has the clipboard at that moment.
    const QList<MadeClipboard::Answer> password{{"text/plain", "hunter2"}}, text{{"text/plain", "text"}};
    const Change other = from({"org.example.other"});
    MadeReading reading;
    reading.reader.setRules({.excluded = {secret}, .areRefillsRead = true});
    SECTION("whose content it may be")
    {
        reading.clipboard.mayBeNext = true;
        reading.clipboard.whileReading = [&] { reading.clipboard.copy(password, from({secret})); };
        reading.clipboard.copy(text, other);
        QTest::qWait(20);
        CHECK(reading.results == QList<ReadingResult>{ReadingResult::Failed, ReadingResult::KeptOut});
        CHECK(reading.entries.isEmpty());
        CHECK_FALSE(reading.soFar);
    }
    SECTION("whose content it may be, in a pause")
    {
        reading.clipboard.mayBeNext = true;
        reading.clipboard.whileReading = [&] { reading.reader.setPaused(true), reading.clipboard.copy(password, other); };
        reading.clipboard.copy(text, other);
        QTest::qWait(20);
        CHECK(reading.entries.isEmpty());
    }
    SECTION("whose content it cannot be")
    {
        reading.clipboard.whileReading = [&] { reading.clipboard.copy(password, from({secret})); };
        reading.clipboard.copy(text, other);
        QTest::qWait(20);
        CHECK(reading.results == QList<ReadingResult>{ReadingResult::Taken, ReadingResult::KeptOut});
    }
    SECTION("and it is not excluded")
    {
        reading.clipboard.mayBeNext = true;
        reading.clipboard.whileReading = [&] { reading.clipboard.copy(text, other); };
        reading.clipboard.copy(text, other);
        QTest::qWait(20);
        CHECK(reading.results == QList<ReadingResult>(2, ReadingResult::Taken));
    }
}

TEST_CASE("Copies that KWin repeats for X11 programs")
{
    Desk desk(true);
    const Installed program(secret), another("org.example.other");
    Excluding reading({secret});
    const auto repeat = [](const Manager& manager) {
        for (int i = 0; i < 40; ++i) {
            manager.copy();
            QTest::qWait(5);
        }
    };
    SECTION("of an excluded program")
    {
        const Manager manager;
        Offering password(window(secret, "hunter2"));
        desk.activate(secret.toUtf8());
        manager.copy();
        password.copy();
        repeat(manager);
        CHECK(reading.resultsAre({ReadingResult::KeptOut}));
        CHECK(password.requests() == QByteArrayList{});
    }
    SECTION("of an excluded program, while a copy of an X11 program is read")
    {
        desk.useX11();
        Offering slow({"--window", "org.example.other", "--text", "slow", "--on-key", "--silent", textName});
        desk.activate("org.example.other");
        slow.copy();
        REQUIRE(eventually([&] { return slow.requests().contains(textName); }));
        desk.useWayland();
        const Offering active(window(secret, "unused"));
        desk.activate(secret.toUtf8(), 100);
        Offering password({"--text", "hunter2"}); // KWin takes a copy without a key press only from a program without a window
        CHECK(reading.resultsAre({ReadingResult::Failed, ReadingResult::KeptOut}));
        CHECK(password.requests() == QByteArrayList{});
    }
    SECTION("of another program")
    {
        const Manager manager;
        for (int i = 0; i < 5; ++i) {
            manager.copy();
            const QString text = "text " + QString::number(i);
            const Offering offer({"--text", text});
            repeat(manager);
            CHECK(reading.titles().value(0) == text);
        }
        CHECK(reading.problems.isEmpty());
    }
    CHECK_FALSE(reading.titles().contains("hunter2"));
}

TEST_CASE("Program with a desktop entry of another name")
{
    // As an AppImage that has been integrated: the window says what the entry is not called.
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desk desk(isWayland);
    const Installed program("appimagekit_12ab-secret", secret);
    Excluding reading({secret});
    Offering offer(window(secret, "hunter2"));
    desk.activate(secret.toUtf8());
    offer.copy();
    CHECK(reading.resultsAre({ReadingResult::KeptOut}));
    CHECK(offer.requests() == QByteArrayList{});
    CHECK(reading.titles() == QStringList{});
}

TEST_CASE("Window that is named after its title")
{
    // As KeePass: Mono gives each window its title as the class, and that of an entry does not name the program.
    const auto [isWayland, isX11Window] = GENERATE(std::pair(true, false), std::pair(true, true), std::pair(false, true));
    INFO((isWayland ? "KWin" : "X11") << (isX11Window ? ", X11 window" : ", Wayland window"));
    Desk desk(isWayland);
    if (isX11Window)
        desk.useX11();
    Excluding reading({"keepass"});
    const MonoProgram mono;
    const QString title = GENERATE("Edit Entry", "test.kdbx - KeePass");
    Offering offer(mono.options(titledWindow(title, "hunter2")), mono.path());
    desk.activate(title.toUtf8());
    offer.copy();
    SECTION("it stays")
    {
        CHECK(reading.resultsAre({ReadingResult::KeptOut}));
    }
    SECTION("it closes")
    {
        QTest::qWait(100);
        offer.close();
        CHECK(reading.resultsAre({ReadingResult::KeptOut}));
    }
    CHECK(offer.requests() == QByteArrayList{});
    CHECK(reading.titles() == QStringList{});
}

TEST_CASE("Name of an excluded program in other arguments")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desk desk(isWayland);
    Excluding reading({"keepass"});
    const QStringList before = GENERATE(QStringList{"/usr/lib/keepass2/KeePass.exe"}, QStringList{"--hidden"});
    Offering offer(before + window("org.example.other", "text"));
    desk.activate("org.example.other");
    offer.copy();
    CHECK(reading.resultsAre({ReadingResult::Taken}));
    CHECK(programOf(reading, "text") == Program{"org.example.other", "org.example.other"});
}

TEST_CASE("Refills stay out until the login ends")
{
    qputenv("XDG_SESSION_ID", "5");
    Desk desk(false);
    const Installed program(secret);
    Excluding reading({secret});
    const auto refill = [&](bool isRead) {
        // What the recorder could not read, and the desktop does not have either.
        auto unread = std::make_unique<Offering>(QStringList{"--text", "x", "--silent", textName});
        const auto before = reading.results.size();
        REQUIRE(eventually([&] { return reading.results.size() > before || !unread->requests().isEmpty(); }));
        REQUIRE(eventually([&] { return reading.results.size() > before; }, 10'000));
        unread.reset();
        QTest::qWait(100);
        Offering earlier(QStringList{"--text", "hunter2"} + refillMarked);
        QTest::qWait(500);
        CHECK(earlier.requests().contains(textName) == isRead);
        CHECK(reading.titles().contains("hunter2") == isRead);

        std::optional<app::Recording::Present> present;
        auto last = std::make_unique<Offering>(QStringList{"--text", "last"});
        REQUIRE(eventually([&] { return reading.titles().value(0) == "last"; }));
        last.reset();
        QTest::qWait(100);
        Offering again(QStringList{"--text", "hunter2"} + refillMarked);
        QTest::qWait(300);
        reading.recording->presentEntry(reading.recording.get(), [&](const app::Recording::Present& answer) { present = answer; });
        REQUIRE(eventually([&] { return present.has_value(); }));
        CHECK_FALSE(present->entry);
        CHECK(present->isRefillUnread == !isRead);
        CHECK(again.requests().contains(textName) == isRead);
    };
    const QString folder = qEnvironmentVariable("XDG_RUNTIME_DIR") + "/clip";
    SECTION("no copy was kept out")
    {
        refill(true);
    }
    SECTION("an excluded copy")
    {
        {
            Offering password(window(secret, "hunter2"));
            desk.activate(secret.toUtf8());
            password.copy();
            REQUIRE(eventually([&] { return reading.results == QList<ReadingResult>{ReadingResult::KeptOut}; }));
        }
        QTest::qWait(700);
        SECTION("the same recorder") {}
        SECTION("another recorder") { reading.killRecorder(); }
        SECTION("both run again")
        {
            reading.stop();
            reading.start();
        }
        refill(false);
        CHECK_FALSE(isInAFile(folder, secret.toUtf8()));

        reading.stop();
        qputenv("XDG_SESSION_ID", "6");
        reading.results.clear();
        {
            Database db(reading.file.path(), SQLITE_OPEN_READWRITE);
            db.exec("DELETE FROM entry");
        }
        reading.start();
        refill(true);
    }
    SECTION("a program excluded while no recorder runs")
    {
        reading.killRecorder();
        killProcess(reading.recording->recorderPid());
        reading.recording->setRules({.excluded = {secret, "org.example.late"}});
        reading.isReady = false;
        REQUIRE(eventually([&] { return reading.isReady; }));
        refill(false);
    }
    SECTION("a pause without a copy")
    {
        reading.recording->setPaused(true);
        QTest::qWait(100);
        reading.recording->setPaused(false);
        refill(true);
    }
    SECTION("a copy during a pause")
    {
        reading.recording->setPaused(true);
        QTest::qWait(100);
        {
            const Offering offer({"--text", "hunter2"});
            QTest::qWait(300);
        }
        reading.recording->setPaused(false);
        reading.killRecorder(); // the next one knows it too
        refill(false);
    }
    SECTION("a copy during a pause while no recorder runs")
    {
        const bool isKilledFirst = GENERATE(true, false);
        const qint64 recorder = reading.recording->recorderPid();
        reading.isReady = false;
        if (!isKilledFirst)
            reading.recording->setPaused(true);
        killProcess(recorder);
        REQUIRE(eventually([&] { return reading.recording->recorderPid() != recorder; }));
        if (isKilledFirst)
            reading.recording->setPaused(true);
        {
            const Offering offer({"--text", "hunter2"});
            REQUIRE(eventually([&] { return reading.isReady; }));
        }
        QTest::qWait(300);
        reading.recording->setPaused(false);
        refill(false);
    }
    SECTION("nobody can say whether there was one")
    {
        reading.stop();
        REQUIRE(QFile::remove(folder + "/refills-readable"));
        reading.start();
        refill(false);
    }
    qunsetenv("XDG_SESSION_ID");
}

TEST_CASE("Recorder without rules reads nothing")
{
    SECTION("two copies before the rules")
    {
        PlayedClip clip({}, PlayedClip::WithoutRules);
        Offering first({"--text", "first"});
        QTest::qWait(300);
        Offering second({"--text", "second"});
        QTest::qWait(2'000);
        CHECK(first.requests().isEmpty());
        CHECK(second.requests().isEmpty());
        clip.giveRules();
        CHECK(clip.has("second"));
        CHECK(first.requests().isEmpty());
        CHECK(eventually([&] { return clip.problems == std::map<ProblemKind, int>{{ProblemKind::TooEarly, 1}}; }));
        const Offering third({"--text", "third"});
        CHECK(clip.has("third"));
        CHECK(clip.texts() == QStringList{"second", "third"});
        CHECK(clip.problems.size() == 1);
    }
    SECTION("the program has closed before the rules come")
    {
        MadeReading reading(MadeReading::Later);
        reading.clipboard.copy({{"text/plain", "text"}});
        reading.clipboard.empty();
        CHECK(reading.problems.isEmpty());
        reading.reader.setRules({});
        reading.reader.begin({});
        CHECK(reading.problems == QList<ProblemKind>{ProblemKind::TooEarly});
        CHECK(reading.clipboard.requests.isEmpty());
        CHECK(reading.entries.isEmpty());
    }
    SECTION("an older clip gives none")
    {
        PlayedClip clip({}, PlayedClip::WithoutRules);
        Offering offer({"--text", "text"});
        clip.connection->send(Welcome{});
        QTest::qWait(1'000);
        CHECK(offer.requests().isEmpty());
        clip.connection->send(Finish{1'000});
        CHECK(eventually([&] { return clip.goodbyes == 1; }));
        CHECK(clip.copies.isEmpty());
        CHECK(clip.problems.empty()); // it could not read that message
    }
}

TEST_CASE("Changes before the rules")
{
    using Content = QList<MadeClipboard::Answer>;
    const Content one{{"text/plain", "one"}}, two{{"text/plain", "two"}}, own{{ownMark, "1"}, {"text/plain", "own"}},
        refill{{refillMark, ""}, {"text/plain", "refill"}}, selected{{selectionMark, ""}, {"text/plain", "selected"}};
    struct Case {
        const char* name;
        std::function<void(MadeReading&)> happens;
        Welcome known;
        int reported;
        QStringList recorded;
    };
    const auto [name, happens, known, reported, recorded] = GENERATE_COPY(values<Case>({
        {"nothing", [](MadeReading&) {}, {}, 0, {}},
        {"one copy", [=](MadeReading& r) { r.clipboard.copy(one); }, {}, 0, {"one"}},
        {"one change for three copies", [=](MadeReading& r) { r.clipboard.copy(one, {.changes = 3}); }, {}, 2, {"one"}},
        {"a closed program, then a copy", [=](MadeReading& r) { r.clipboard.copy(one), r.clipboard.empty(), r.clipboard.copy(two); }, {}, 1, {"two"}},
        {"told anew by the desktop", [=](MadeReading& r) { r.clipboard.copy(one, {.present = true}); }, {}, 0, {"one"}},
        {"a refill", [=](MadeReading& r) { r.clipboard.copy(refill); }, {}, 0, {}},
        {"a refill told by the source", [=](MadeReading& r) { r.clipboard.copy(one, {.refill = true}); }, {}, 0, {}},
        {"a copy, then its refill", [=](MadeReading& r) { r.clipboard.copy(one), r.clipboard.empty(), r.clipboard.copy(refill); }, {}, 1, {}},
        {"Clip's own", [=](MadeReading& r) { r.clipboard.copy(own); }, {}, 0, {}},
        {"a copy, then Clip's own", [=](MadeReading& r) { r.clipboard.copy(one), r.clipboard.copy(own); }, {}, 1, {}},
        {"a selection copied by Klipper", [=](MadeReading& r) { r.clipboard.copy(selected); }, {}, 0, {}},
        {"in a pause", [=](MadeReading& r) { r.clipboard.copy(one), r.clipboard.copy(two); }, {.paused = true}, 0, {}},
        {"at a login", [=](MadeReading& r) { r.clipboard.copy(one), r.clipboard.copy(two); }, {.isLogin = true}, 0, {}},
        {"kept out before", [=](MadeReading& r) { r.clipboard.copy(one); }, {.keptOut = true}, 0, {}},
    }));
    INFO(name);
    MadeReading reading(MadeReading::Later);
    happens(reading);
    CHECK(reading.clipboard.requests.isEmpty());
    CHECK(reading.present() == 0);
    CHECK(reading.problems.isEmpty());
    reading.reader.setRules({});
    reading.reader.begin(known);
    CHECK(reading.problems == QList<ProblemKind>(reported, ProblemKind::TooEarly));
    QStringList texts;
    for (const NewEntry& entry : std::as_const(reading.entries))
        texts << QString::fromUtf8(entry.formats.value(0).data);
    CHECK(texts == recorded);
    if (recorded.isEmpty())
        CHECK(reading.clipboard.requests.isEmpty());
    else
        CHECK(reading.onlyIfNew == QList<bool>{true}); // clip may have it from an earlier recorder
    CHECK(reading.present() == (recorded.isEmpty() ? 0 : 1));

    // What came then has no effect any more.
    if (known.paused)
        reading.reader.setPaused(false);
    reading.clipboard.copy({{"text/plain", "next"}});
    CHECK(reading.newest().summary.title == "next");
    CHECK(reading.problems.size() == reported);
}

TEST_CASE("Program of a copy from before the rules")
{
    const Program editor{"editor", "Editor"};
    MadeReading reading(MadeReading::Later);
    Change change;
    change.findProgram = [&](FirstReport) { return FoundProgram{editor, {editor.id}}; };
    reading.clipboard.copy({{"text/plain", "text"}}, change);
    const qint64 copiedAt = QDateTime::currentMSecsSinceEpoch();
    QTest::qWait(300);
    reading.reader.setRules({});
    reading.reader.begin({});
    REQUIRE(reading.entries.size() == 1);
    CHECK(reading.entries.first().program == editor);
    CHECK(reading.entries.first().copiedAtMs <= copiedAt);
}

TEST_CASE("Excluded copy stays out after a restart")
{
    const bool isQuit = GENERATE(true, false);
    INFO((isQuit ? "quit" : "killed"));
    qputenv("XDG_SESSION_ID", "5");
    Desk desk(false);
    const Installed program(secret);
    Excluding reading({secret});
    auto offer = std::make_unique<Offering>(window(secret, "hunter2"));
    desk.activate(secret.toUtf8());
    offer->copy();
    REQUIRE(reading.resultsAre({ReadingResult::KeptOut}));
    if (isQuit) {
        bool isOver = false;
        QObject::connect(reading.recording.get(), &app::Recording::finished, reading.recording.get(), [&] { isOver = true; });
        reading.recording->finish(3'000);
        REQUIRE(eventually([&] { return isOver; }));
    }
    reading.stop();
    const QDir folder(qEnvironmentVariable("XDG_RUNTIME_DIR") + "/clip");
    for (const QString& note : folder.entryList(QDir::Files | QDir::Hidden)) {
        if (note == "recorder.lock") // of Qt: the process and the computer
            continue;
        INFO(note.toStdString());
        CHECK(bytesOf(folder.filePath(note)) == "5"); // the login and nothing else
    }
    CHECK(folder.exists("kept-out"));
    reading.start(); // whose the content is cannot be known now
    QTest::qWait(500);
    CHECK(offer->requests() == QByteArrayList{});
    CHECK(reading.titles() == QStringList{});

    offer.reset();
    QTest::qWait(700);
    const Offering next({"--text", "next"});
    CHECK(eventually([&] { return reading.titles() == QStringList{"next"}; }));
    CHECK(eventually([&] { return !folder.exists("kept-out"); }));
    qunsetenv("XDG_SESSION_ID");
}

TEST_CASE("Copies from known managers stay out")
{
    // The real programs, without any setting.
    const X11Client desk;
    RunningClip clip;
    for (const app::Exclusion& manager : app::knownManagers()) {
        QStringList ids = manager.ids;
        for (const QString& id : manager.ids)
            ids << id.toUpper();
        for (const QString& id : std::as_const(ids)) {
            INFO(id.toStdString());
            Offering offer(window(id, "hunter2"));
            desk.activate(id.toUtf8());
            offer.copy();
            QTest::qWait(200);
            CHECK(offer.requests() == QByteArrayList{});
        }
    }
    QTest::qWait(700);
    CHECK(clip.records("ordinary"));
    CHECK(clip.titles() == QStringList{"ordinary"});
}

TEST_CASE("Rules stay while Clip is gone")
{
    Desk desk(false);
    const Installed program(secret);
    PlayedClip clip({}, PlayedClip::WithoutRules);
    clip.rules.excluded = {secret};
    clip.rules.login = "5";
    clip.giveRules();
    REQUIRE(eventually([&] { return clip.isReady; }));
    const QString note = clip.runtime() + "/clip/kept-out"; // for the next start, if both end before clip comes back
    Offering password(window(secret, "hunter2"));
    desk.activate(secret.toUtf8());
    clip.goAway();
    password.copy();
    QTest::qWait(300);
    CHECK(password.requests() == QByteArrayList{});
    CHECK(bytesOf(note) == "5");
    password.close();
    QTest::qWait(700);
    const Offering offer({"--text", "ordinary"});
    QTest::qWait(500);
    CHECK_FALSE(QFile::exists(note));
    clip.listen();
    CHECK(clip.has("ordinary"));
    CHECK(clip.texts() == QStringList{"ordinary"});
    CHECK(clip.problems.empty());
    CHECK(clip.starts() == 1);
}
