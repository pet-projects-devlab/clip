#include "../../recorder/tests/eventually.hpp"
#include "history_fixture.hpp" // readable values
#include "offered_entry.hpp"
#include "paste.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QTest>
#include <QThread>
#include <QTimer>

#include <atomic>
#include <thread>

using namespace clip;
using namespace clip::app;
using clip::test::eventually;

namespace {

constexpr PasteTimings quick{.gapMs = 10, .settleMs = 10, .limitMs = 250, .againMs = 10, .choiceMs = 900, .ownKeysMs = 500, .lateMs = 600};
const Target target{"window 1", "org.example.target", "", "Target", 42};

// Records every key; its answers come later, as those of a real desktop.
class PlayedDesktop : public KeyPasteDesktop {
public:
    PlayedDesktop() : KeyPasteDesktop(quick) {}

    Check state{.isTargetActive = true, .ownsClipboard = true, .isUserKeyDown = false};
    bool isTaken = false;
    bool answers = true;
    int checks = 0;
    int activated = 0;
    QStringList keys;                                 // "+Ctrl", "-Ctrl"
    std::function<void(int)> beforeCheck = [](int) {}; // with its number, from 1 on
    std::function<void(const QString&)> afterKey = [](const QString&) {};

    Access access() const override { return Access::Ready; }
    std::optional<Target> active() const override { return state.isTargetActive ? std::optional(target) : std::nullopt; }
    std::optional<Target> lastUsed() const override { return target; }
    void activate(const Target&) override { ++activated; }
    void askReleased(std::function<void(bool)> answer) override { later([this, answer] { answer(!state.isUserKeyDown); }); }
    void askTaken(PasteKeys, std::function<void(bool)> answer) override { later([this, answer] { answer(isTaken); }); }
    // As when another window has become active.
    void loseTarget()
    {
        state.isTargetActive = false;
        emit changed();
    }

protected:
    void check(const Target&, const QSet<PasteKey>& own, std::function<void(Check)> answer) override
    {
        ownAtCheck = own;
        beforeCheck(++checks);
        later([this, answer] { answer(state); });
    }
    void press(PasteKey key) override { note('+', key); }
    void release(PasteKey key) override { note('-', key); }

public:
    QSet<PasteKey> ownAtCheck;
    bool hasLeft = false;
    bool hasLeftTarget() const override { return hasLeft; }

private:
    void later(const std::function<void()>& answer)
    {
        if (answers)
            QMetaObject::invokeMethod(this, answer, Qt::QueuedConnection);
    }
    void note(char sign, PasteKey key)
    {
        static const QHash<PasteKey, QString> names{{PasteKey::Ctrl, "Ctrl"}, {PasteKey::Shift, "Shift"}, {PasteKey::V, "V"}, {PasteKey::Insert, "Insert"}};
        keys << QLatin1Char(sign) + names[key];
        afterKey(keys.last());
    }
};

struct PasteTest {
    PlayedDesktop desktop;
    Paste paste{desktop, quick};
    QList<Outcome> outcomes;
    int closings = 0;
    int withdrawals = 0;
    bool isReleasedInWindow = true;

    PasteTest()
    {
        QObject::connect(&paste, &Paste::finished, &paste, [this](Outcome outcome) { outcomes << outcome; });
        QObject::connect(&paste, &Paste::closeWindow, &paste, [this] { ++closings; });
        QObject::connect(&paste, &Paste::takenLate, &paste, [this] { ++withdrawals; });
    }
    void begin(PasteKeys keys = PasteKeys::CtrlV)
    {
        paste.begin({target, EntryType::Text, keys}, [this] { return isReleasedInWindow; });
    }
    void choose(PasteKeys keys = PasteKeys::CtrlV)
    {
        begin(keys);
        paste.copied();
    }
    // The target asks for the data as soon as it has this key.
    void takeAt(const QString& key, qint64 bytes = 10)
    {
        desktop.afterKey = [this, key, bytes](const QString& now) {
            if (now == key)
                QMetaObject::invokeMethod(&paste, [this, bytes] { paste.requested(bytes); }, Qt::QueuedConnection);
        };
    }
    [[nodiscard]] bool ends(Outcome outcome)
    {
        return eventually([&] { return !outcomes.isEmpty(); }) && outcomes == QList{outcome};
    }
};

const QStringList ctrlV{"+Ctrl", "+V", "-V", "-Ctrl"};

} // namespace

TEST_CASE("Keys held down after the choice")
{
    PasteTest test;
    test.takeAt("+V");
    test.isReleasedInWindow = false;
    SECTION("for a moment")
    {
        test.choose();
        QTest::qWait(120);
        CHECK(test.closings == 0);
        CHECK(test.desktop.keys.isEmpty());
        test.isReleasedInWindow = true;
        CHECK(test.ends(Outcome::Arrived));
        CHECK(test.closings == 1);
        CHECK(test.desktop.activated == 1);
        CHECK(test.desktop.keys == ctrlV);
    }
    SECTION("too long")
    {
        test.choose();
        CHECK(test.ends(Outcome::NotSent));
        test.isReleasedInWindow = true; // later the window closes by itself
        QTest::qWait(150);
        CHECK(test.closings == 0);
        CHECK(test.desktop.activated == 0);
        CHECK(test.desktop.keys.isEmpty());
    }
    SECTION("a modifier that only the desktop knows of")
    {
        test.isReleasedInWindow = true;
        test.desktop.state.isUserKeyDown = true;
        test.choose();
        CHECK(test.ends(Outcome::NotSent));
        CHECK(test.desktop.keys.isEmpty());
    }
}

TEST_CASE("Too late for the keys")
{
    PasteTest test;
    test.begin();
    QTest::qWait(quick.choiceMs + 50);
    CHECK(test.outcomes.isEmpty()); // the copy has a limit of its own
    test.paste.copied();
    CHECK(test.ends(Outcome::NotSent));
    CHECK(test.closings == 1);
    CHECK(test.desktop.activated == 0);
    CHECK(test.desktop.keys.isEmpty());
}

TEST_CASE("Program ignores the paste")
{
    PasteTest test;
    test.choose();
    test.paste.requested(10); // from before the keys: does not count
    CHECK(test.ends(Outcome::NotTaken));
    QTest::qWait(100);
    CHECK(test.desktop.keys == ctrlV); // once only
    CHECK(test.withdrawals == 0);
}

TEST_CASE("Program ignores the paste, and the keyboard goes elsewhere")
{
    PasteTest test;
    test.desktop.hasLeft = true;
    test.choose();
    CHECK(test.ends(Outcome::Unsure)); // it may read later, so nobody is told to press the keys again
    CHECK(test.desktop.keys == ctrlV);
}

TEST_CASE("Program takes the entry late")
{
    PasteTest test;
    test.choose();
    REQUIRE(test.ends(Outcome::NotTaken));
    SECTION("late")
    {
        test.paste.requested(10);
        test.paste.requested(10);
        CHECK(test.withdrawals == 1);
    }
    SECTION("too late")
    {
        QTest::qWait(quick.lateMs + 50);
        test.paste.requested(10);
        CHECK(test.withdrawals == 0);
    }
    SECTION("after the end")
    {
        test.paste.end();
        test.paste.requested(10);
        CHECK(test.withdrawals == 0);
    }
    CHECK(test.outcomes.size() == 1);
    CHECK(test.desktop.keys == ctrlV);
}

TEST_CASE("Keys of each rule")
{
    PasteTest test;
    test.takeAt(GENERATE(as<QString>(), "+V", "+Insert"));
    struct Case { PasteKeys keys; QStringList expected; QSet<PasteKey> own; };
    const Case c = GENERATE(
        Case{PasteKeys::CtrlV, ctrlV, {PasteKey::Ctrl}},
        Case{PasteKeys::CtrlShiftV, {"+Ctrl", "+Shift", "+V", "-V", "-Shift", "-Ctrl"}, {PasteKey::Ctrl, PasteKey::Shift}},
        Case{PasteKeys::CtrlShiftInsert, {"+Ctrl", "+Shift", "+Insert", "-Insert", "-Shift", "-Ctrl"}, {PasteKey::Ctrl, PasteKey::Shift}});
    test.choose(c.keys);
    REQUIRE(eventually([&] { return !test.outcomes.isEmpty(); }));
    CHECK(test.desktop.keys == c.expected);
    CHECK(test.desktop.ownAtCheck == c.own);
    CHECK(test.desktop.checks == 3);
}

TEST_CASE("Checks that fail at every step")
{
    PasteTest test;
    const int number = GENERATE(1, 2, 3); // before and after the pause, and with Ctrl down
    struct Case { Check state; Outcome outcome; };
    const Case c = GENERATE(Case{{false, true, false}, Outcome::NotSent}, Case{{true, false, false}, Outcome::ClipboardLost},
                            Case{{true, true, true}, Outcome::NotSent});
    test.desktop.beforeCheck = [&](int now) {
        if (now == number)
            test.desktop.state = c.state;
    };
    test.choose();
    CHECK(test.ends(c.outcome));
    CHECK(test.desktop.keys == (number == 3 ? QStringList{"+Ctrl", "-Ctrl"} : QStringList()));
}

TEST_CASE("Desktop that does not answer")
{
    PasteTest test;
    const int number = GENERATE(0, 1, 2, 3);
    test.desktop.answers = number != 0;
    test.desktop.beforeCheck = [&](int now) { test.desktop.answers = now < number; };
    test.choose();
    CHECK(test.ends(Outcome::NotSent));
    CHECK(test.desktop.keys == (number == 3 ? QStringList{"+Ctrl", "-Ctrl"} : QStringList()));
}

TEST_CASE("Combination belongs to the desktop")
{
    PasteTest test;
    test.desktop.isTaken = true;
    test.choose();
    CHECK(test.ends(Outcome::KeyTaken));
    CHECK(test.desktop.keys.isEmpty());
}

TEST_CASE("Target goes while the keys are down")
{
    PasteTest test;
    const auto [key, expected, outcome] = GENERATE(table<QString, QStringList, Outcome>({
        {"+Ctrl", {"+Ctrl", "-Ctrl"}, Outcome::NotSent},
        {"+Shift", {"+Ctrl", "+Shift", "-Shift", "-Ctrl"}, Outcome::NotSent},
        {"+V", {"+Ctrl", "+Shift", "+V", "-V", "-Shift", "-Ctrl"}, Outcome::NotTaken},
        {"-V", {"+Ctrl", "+Shift", "+V", "-V", "-Shift", "-Ctrl"}, Outcome::NotTaken}}));
    test.desktop.afterKey = [&test, key = key](const QString& now) {
        if (now == key)
            QMetaObject::invokeMethod(&test.desktop, [&test] { test.desktop.loseTarget(); }, Qt::QueuedConnection);
    };
    test.choose(PasteKeys::CtrlShiftV);
    CHECK(test.ends(outcome));
    CHECK(test.desktop.keys == expected);
}

TEST_CASE("Request between the key events")
{
    PasteTest test;
    const qint64 bytes = GENERATE(4'096, 4'097);
    const bool isLarge = bytes > 4'096;
    const QString key = GENERATE(as<QString>(), "+Ctrl", "+Shift", "+V", "-V", "-Shift");
    const bool isBeforeV = key == "+Ctrl" || key == "+Shift";
    qsizetype known = -1; // how many events had gone out when the data did
    test.desktop.afterKey = [&](const QString& now) {
        if (now == key)
            QMetaObject::invokeMethod(&test.paste, [&] {
                test.paste.requested(bytes);
                known = test.desktop.keys.size();
            }, Qt::QueuedConnection);
    };
    test.choose(PasteKeys::CtrlShiftV);
    CHECK(test.ends(!isBeforeV ? Outcome::Arrived : isLarge ? Outcome::NotSent : Outcome::NotTaken));
    const auto count = [&](const char* sign) { return test.desktop.keys.filter(QString(sign)).size(); };
    CHECK(count("+") == count("-"));
    CHECK(test.desktop.keys.contains("+V") == !(isBeforeV && isLarge));
    if (isLarge)
        CHECK(known == test.desktop.keys.size()); // nothing was down any more
}

TEST_CASE("Clip is held up while it waits for the proof")
{
    PasteTest test;
    // Handing over something large, longer than the limit; the request of the target waits meanwhile.
    test.desktop.afterKey = [&](const QString& now) {
        if (now == "-Ctrl")
            QTimer::singleShot(0, &test.paste, [&] {
                QThread::msleep(static_cast<unsigned long>(quick.limitMs) + 100);
                QMetaObject::invokeMethod(&test.paste, [&] { test.paste.requested(10); }, Qt::QueuedConnection);
            });
    };
    test.choose();
    CHECK(test.ends(Outcome::Arrived));
}

TEST_CASE("Window that has lost the keyboard")
{
    PasteTest test;
    test.takeAt("+V");
    test.isReleasedInWindow = false; // it will not hear of the release any more
    test.begin();
    test.paste.windowClosed();
    test.paste.copied();
    CHECK(test.ends(Outcome::Arrived));
    CHECK(test.closings == 0);
    CHECK(test.desktop.activated == 0); // it only looks
}

TEST_CASE("Second choice or the end at every step")
{
    PasteTest test;
    const bool isEnd = GENERATE(true, false);
    const QString at = GENERATE(as<QString>(), "copy", "check 1", "check 2", "check 3", "+Ctrl", "+V", "-V", "proof", "late");
    bool isDone = false;
    const auto act = [&] {
        if (std::exchange(isDone, true))
            return;
        if (isEnd)
            test.paste.end();
        else
            test.choose();
    };
    test.desktop.beforeCheck = [&](int now) {
        if (at == "check " + QString::number(now))
            QMetaObject::invokeMethod(&test.paste, act, Qt::QueuedConnection);
    };
    qsizetype before = 0; // events until then
    test.desktop.afterKey = [&](const QString& now) {
        if (isDone && now == "+V")
            QMetaObject::invokeMethod(&test.paste, [&] { test.paste.requested(10); }, Qt::QueuedConnection);
        if (!isDone && (now == at || (at == "proof" && now == "-Ctrl")))
            QMetaObject::invokeMethod(&test.paste, act, Qt::QueuedConnection);
    };
    test.begin();
    if (at == "copy") {
        QTest::qWait(30);
        act();
    } else {
        test.paste.copied();
    }
    if (at == "late") {
        REQUIRE(test.ends(Outcome::NotTaken));
        test.outcomes.clear();
        before = test.desktop.keys.size();
        act();
    }
    REQUIRE(eventually([&] { return isDone; }));
    if (isEnd) {
        QTest::qWait(quick.limitMs + 150);
        CHECK(test.outcomes.isEmpty());
    } else {
        CHECK(test.ends(Outcome::Arrived)); // of the second one only
        CHECK(test.desktop.keys.sliced(std::max<qsizetype>(before, test.desktop.keys.size() - 4)) == ctrlV);
    }
    for (const char* key : {"Ctrl", "V"})
        CHECK(test.desktop.keys.count(QString("+") + key) == test.desktop.keys.count(QString("-") + key));
}

TEST_CASE("Words for what has become of a paste")
{
    const auto said = [](Outcome outcome, EntryType type, PasteKeys keys, Language language) {
        return pasteWords(outcome, type, keys, Wording(language));
    };
    struct Case { Outcome outcome; EntryType type; PasteKeys keys; QString russian, english; };
    for (const Case& c : {
             Case{Outcome::Arrived, EntryType::Text, PasteKeys::CtrlV, "", ""},
             Case{Outcome::NotSent, EntryType::Text, PasteKeys::CtrlV, "Скопировано. Нажмите Ctrl+V", "Copied. Press Ctrl+V"},
             Case{Outcome::NotSent, EntryType::Image, PasteKeys::CtrlShiftV, "Скопировано. Нажмите Ctrl+Shift+V", "Copied. Press Ctrl+Shift+V"},
             Case{Outcome::NotTaken, EntryType::Text, PasteKeys::CtrlShiftInsert, "Скопировано. Нажмите Ctrl+Shift+Insert",
                  "Copied. Press Ctrl+Shift+Insert"},
             Case{Outcome::NotTaken, EntryType::Link, PasteKeys::CtrlV, "Скопировано. Нажмите Ctrl+V", "Copied. Press Ctrl+V"},
             Case{Outcome::NotTaken, EntryType::Image, PasteKeys::CtrlV, "Скопировано. Похоже, программа не принимает картинки",
                  "Copied. The program does not seem to take pictures"},
             Case{Outcome::NotTaken, EntryType::Files, PasteKeys::CtrlV, "Скопировано. Похоже, программа не принимает файлы",
                  "Copied. The program does not seem to take files"},
             Case{Outcome::Unsure, EntryType::Text, PasteKeys::CtrlV, "Если текст не появился, нажмите Ctrl+V", "If the text did not appear, press Ctrl+V"},
             Case{Outcome::Unsure, EntryType::Link, PasteKeys::CtrlShiftV, "Если текст не появился, нажмите Ctrl+Shift+V",
                  "If the text did not appear, press Ctrl+Shift+V"},
             Case{Outcome::Unsure, EntryType::Image, PasteKeys::CtrlV, "Если запись не появилась, нажмите Ctrl+V", "If the entry did not appear, press Ctrl+V"},
             Case{Outcome::Unsure, EntryType::Files, PasteKeys::CtrlV, "Если запись не появилась, нажмите Ctrl+V", "If the entry did not appear, press Ctrl+V"},
             Case{Outcome::MaybeElsewhere, EntryType::Text, PasteKeys::CtrlV, "Текст мог попасть в другое окно. Проверьте, прежде чем вставлять ещё раз",
                  "The text may have gone to another window. Check before you paste again"},
             Case{Outcome::MaybeElsewhere, EntryType::Link, PasteKeys::CtrlV, "Текст мог попасть в другое окно. Проверьте, прежде чем вставлять ещё раз",
                  "The text may have gone to another window. Check before you paste again"},
             Case{Outcome::MaybeElsewhere, EntryType::Image, PasteKeys::CtrlV, "Запись могла попасть в другое окно. Проверьте, прежде чем вставлять ещё раз",
                  "The entry may have gone to another window. Check before you paste again"},
             Case{Outcome::MaybeElsewhere, EntryType::Files, PasteKeys::CtrlV, "Запись могла попасть в другое окно. Проверьте, прежде чем вставлять ещё раз",
                  "The entry may have gone to another window. Check before you paste again"},
             Case{Outcome::KeyTaken, EntryType::Text, PasteKeys::CtrlShiftV,
                  "Скопировано. Clip не может вставить: сочетание Ctrl+Shift+V занято в системе",
                  "Copied. Clip cannot paste: Ctrl+Shift+V is taken by a global shortcut"},
             Case{Outcome::ClipboardLost, EntryType::Text, PasteKeys::CtrlV, "Не вставлено: буфер обмена изменила другая программа",
                  "Not pasted: another program has changed the clipboard"}}) {
        INFO(c.english.toStdString());
        CHECK(said(c.outcome, c.type, c.keys, Language::Russian) == c.russian);
        CHECK(said(c.outcome, c.type, c.keys, Language::English) == c.english);
    }
}

TEST_CASE("Request of a program that is known, unknown or still looked for")
{
    PasteTest test;
    int prepared = 0, unknown = 0;
    std::function<void(ReaderIs)> answer;
    test.paste.findReaderWith([&](qint64 pid) { prepared += pid == target.pid; }, [&](std::function<void(ReaderIs)> then) { answer = std::move(then); });
    QObject::connect(&test.paste, &Paste::readerUnknown, &test.paste, [&] { ++unknown; });
    test.takeAt("-Ctrl");
    test.choose();
    REQUIRE(eventually([&] { return bool(answer); }));
    CHECK(prepared == 1);
    CHECK(test.outcomes.isEmpty());
    SECTION("the target")
    {
        answer(ReaderIs::Target);
        CHECK(test.outcomes == QList{Outcome::Arrived});
        CHECK(unknown == 0);
    }
    SECTION("it cannot be found")
    {
        answer(ReaderIs::Unknown);
        CHECK(test.outcomes == QList{Outcome::Arrived});
        CHECK(unknown == 1);
    }
    SECTION("no answer before the limit")
    {
        CHECK(test.ends(Outcome::Arrived));
        CHECK(unknown == 1);
        answer(ReaderIs::Other); // too late to matter
        CHECK(test.outcomes.size() == 1);
    }
    SECTION("another one, and later the target")
    {
        answer(ReaderIs::Other);
        CHECK(test.ends(Outcome::NotTaken));
        CHECK(unknown == 0);
        test.paste.requested(10);
        CHECK(test.withdrawals == 0);
        answer(ReaderIs::Target);
        CHECK(test.withdrawals == 1);
    }
}

TEST_CASE("Request that only the time can prove")
{
    PasteTest test;
    ReaderIs reader = ReaderIs::Unproved;
    bool isProved = false;
    QList<std::pair<qint64, qint64>> times;
    test.paste.findReaderWith([](qint64) {}, [&](const std::function<void(ReaderIs)>& answer) { answer(reader); });
    test.paste.proveWith([&](qint64 askedAt, qint64 pressedAt) {
        times << std::pair(askedAt, pressedAt);
        return isProved;
    });
    SECTION("it does")
    {
        isProved = true;
        test.takeAt("-V");
        test.choose();
        CHECK(test.ends(Outcome::Arrived));
        REQUIRE(times.size() == 1);
        CHECK(times.first().first >= times.first().second);
    }
    SECTION("it does not")
    {
        test.takeAt("-V");
        test.choose();
        CHECK(test.ends(Outcome::Unsure));
        test.paste.requested(10);
        CHECK(test.withdrawals == 0);
        CHECK(test.outcomes.size() == 1);
    }
    SECTION("before the keys nothing counts")
    {
        isProved = true;
        test.takeAt("+Ctrl");
        test.choose();
        CHECK(test.ends(Outcome::NotTaken));
        CHECK(times.isEmpty());
    }
    SECTION("after the limit only the target itself counts")
    {
        isProved = true;
        test.choose();
        REQUIRE(test.ends(Outcome::NotTaken));
        test.paste.requested(10);
        CHECK(test.withdrawals == 0);
        reader = ReaderIs::Target;
        test.paste.requested(10);
        CHECK(test.withdrawals == 1);
    }
}

TEST_CASE("Another entry of Clip is offered meanwhile")
{
    const auto offer = [](qint64 id) {
        auto entry = std::make_unique<OfferedEntry>(id);
        entry->setText(QString::number(id));
        OfferedEntry::offer(std::move(entry));
        REQUIRE(eventually([&] { return OfferedEntry::current() && OfferedEntry::current()->id() == id; }));
    };
    PasteTest test;
    test.desktop.state.isUserKeyDown = true;
    offer(1);
    test.choose();
    QTest::qWait(50);
    offer(2); // read long before, for example, and only now ready
    test.desktop.state.isUserKeyDown = false;
    CHECK(test.ends(Outcome::ClipboardLost));
    CHECK(test.desktop.keys.isEmpty());
}

TEST_CASE("Request in another thread")
{
    // Newer versions of KGuiAddons hand the clipboard over in a thread of their own, and the pipe is open only there.
    const ReaderIs reader = GENERATE(ReaderIs::Target, ReaderIs::Other);
    const bool isAnsweredLater = GENERATE(false, true);
    PasteTest test;
    std::atomic<std::thread::id> askedIn{};
    test.paste.findReaderWith([](qint64) {}, [&](const std::function<void(ReaderIs)>& answer) {
        askedIn = std::this_thread::get_id();
        if (isAnsweredLater)
            QMetaObject::invokeMethod(qApp, [answer, reader] { answer(reader); }, Qt::QueuedConnection);
        else
            answer(reader);
    });
    std::optional<std::thread::id> toldIn;
    QObject::connect(&test.paste, &Paste::finished, qApp, [&](Outcome) { toldIn = std::this_thread::get_id(); }, Qt::DirectConnection);
    std::thread::id other;
    test.desktop.afterKey = [&](const QString& key) {
        if (key != u"-V")
            return;
        std::thread thread([&] { test.paste.requested(10); });
        other = thread.get_id();
        thread.join();
    };
    test.choose();
    CHECK(test.ends(reader == ReaderIs::Target ? Outcome::Arrived : Outcome::NotTaken));
    CHECK(askedIn.load() == other);
    CHECK(toldIn == std::this_thread::get_id());
}
