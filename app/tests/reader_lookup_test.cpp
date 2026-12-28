#include "../../recorder/tests/eventually.hpp"
#include "reader_lookup.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QElapsedTimer>
#include <QProcess>

#include <atomic>
#include <thread>

using namespace clip::app;
using namespace clip::test;

namespace {

// A shell that has said "ready" after this. Its standard input is a pipe from here.
class Shell {
public:
    explicit Shell(const QString& script)
    {
        m_process.start("/bin/sh", {"-c", script});
        REQUIRE(eventually([&] { return m_process.readAllStandardOutput().contains("ready"); }));
    }
    ~Shell() { end(); }
    void end()
    {
        m_process.kill();
        m_process.waitForFinished();
    }
    qint64 pid() const { return m_process.processId(); }

private:
    QProcess m_process;
};

const QString reads = QStringLiteral("echo ready; cat >/dev/null");
const QString childReads = QStringLiteral("exec 3<&0 </dev/null; cat <&3 >/dev/null & exec 3<&-; echo ready; wait");
const QString readsNothing = QStringLiteral("exec </dev/null; echo ready; sleep 60");

struct Asking {
    std::optional<Reader> answer;
    void ask(ReaderLookup& lookup)
    {
        lookup.find([this](Reader reader) { answer = reader; });
    }
    [[nodiscard]] bool isAnswered() { return eventually([&] { return answer.has_value(); }); }
};

} // namespace

TEST_CASE("Who reads a pipe")
{
    ReaderLookup lookup(0);
    Asking asking;
    SECTION("the target")
    {
        const Shell before(reads); // its pipe was there before, so it does not count
        // The target is known before it asks, so here it gets its pipe between the two calls.
        lookup.prepare(0);
        const Shell target(reads);
        lookup.setTarget(target.pid());
        asking.ask(lookup);
        REQUIRE(asking.isAnswered());
        CHECK(asking.answer->kind == Reader::Kind::Target);
        CHECK(asking.answer->pid == target.pid());
    }
    SECTION("a child of the target")
    {
        lookup.prepare(0);
        const Shell target(childReads);
        lookup.setTarget(target.pid());
        asking.ask(lookup);
        REQUIRE(asking.isAnswered());
        CHECK(asking.answer->kind == Reader::Kind::Target);
        CHECK(asking.answer->pid != target.pid());
    }
    SECTION("another program")
    {
        const Shell target(readsNothing);
        lookup.prepare(target.pid());
        const Shell other(reads);
        asking.ask(lookup);
        REQUIRE(asking.isAnswered());
        CHECK(asking.answer->kind == Reader::Kind::Other);
        CHECK(asking.answer->pid == other.pid());
    }
    SECTION("nobody any more")
    {
        const Shell target(readsNothing);
        lookup.prepare(target.pid());
        const Shell gone(readsNothing);
        asking.ask(lookup);
        REQUIRE(asking.isAnswered());
        CHECK(asking.answer->kind == Reader::Kind::NotFound);
    }
    SECTION("two pipes at once, or none")
    {
        const Shell target(readsNothing);
        lookup.prepare(target.pid());
        asking.ask(lookup);
        REQUIRE(asking.isAnswered());
        CHECK(asking.answer->kind == Reader::Kind::NotFound);
        asking.answer.reset();
        const Shell first(reads), second(reads);
        asking.ask(lookup);
        REQUIRE(asking.isAnswered());
        CHECK(asking.answer->kind == Reader::Kind::NotFound);
    }
}

TEST_CASE("Slow search for the reader")
{
    ReaderLookup lookup(300);
    Shell target(readsNothing);
    lookup.prepare(target.pid());
    Shell reader(reads);
    Asking asking;
    QElapsedTimer clock;
    clock.start();
    asking.ask(lookup);
    CHECK(clock.elapsed() < 50);
    CHECK_FALSE(asking.answer);
    SECTION("answers later") { CHECK(asking.isAnswered()); }
    SECTION("the target ends meanwhile")
    {
        target.end();
        REQUIRE(asking.isAnswered());
        CHECK(asking.answer->kind == Reader::Kind::Other);
    }
    SECTION("the reader ends meanwhile")
    {
        reader.end();
        REQUIRE(asking.isAnswered());
        CHECK(asking.answer->kind == Reader::Kind::NotFound);
    }
}

TEST_CASE("Search for the reader ends with its owner")
{
    bool isAnswered = false;
    QElapsedTimer clock;
    {
        ReaderLookup lookup(10'000);
        lookup.prepare(1);
        const Shell reader(reads);
        lookup.find([&](Reader) { isAnswered = true; });
        clock.start();
    }
    CHECK(clock.elapsed() < 1'000);
    QTest::qWait(50);
    CHECK_FALSE(isAnswered);
}

TEST_CASE("Two searches at once")
{
    ReaderLookup lookup(5);
    const Shell target(readsNothing);
    lookup.prepare(target.pid());
    const Shell reader(reads);
    std::atomic<int> found = 0;
    const auto ask = [&] {
        for (int i = 0; i < 20; ++i)
            lookup.find([&](Reader answer) { found += answer.pid == reader.pid(); });
    };
    std::thread other(ask);
    ask();
    other.join();
    CHECK(eventually([&] { return found == 40; }));
}
