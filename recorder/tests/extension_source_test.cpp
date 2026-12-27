#include "extension_source.hpp"
#include "played_extension.hpp"
#include "reader_fixture.hpp"

#include <catch2/generators/catch_generators.hpp>

#include <QDBusConnectionInterface>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QLocalSocket>

using namespace clip;
using namespace clip::handover;
using namespace clip::recorder;
using namespace clip::test;
using namespace std::chrono_literals;

namespace {

constexpr ExtensionSource::Times quick{.silenceMs = 600, .reserveMs = 200};

// The source with an extension that has reported one format.
class Connected {
public:
    explicit Connected(const QStringList& formats = {"a/b"})
    {
        source.setListener([this](const Change& change) { changes.push_back(change); });
        extension.hello();
        extension.changed(1, false, false, formats);
        REQUIRE(eventually([&] { return changes.size() == 1; }));
    }

    RuntimeFolder runtime;
    ExtensionSource source{quick};
    std::vector<Change> changes;
    PlayedExtension extension{runtime.socket()};
};

QString wait(ExtensionPart& part, const QString& answer)
{
    while (!part.isCancelled)
        std::this_thread::sleep_for(5ms);
    return answer;
}

} // namespace

TEST_CASE("Extension source outcomes")
{
    struct Row {
        std::string name;
        ExtensionPart::Reading reading;
        Outcome outcome;
        QByteArray data;
        int cancels;
    };
    const QByteArray large(3'000'000, 'x');
    const auto [name, reading, outcome, data, cancels] = GENERATE_COPY(values<Row>({
        {"complete", [](ExtensionPart& part, int pipe) { return part.give(pipe, "Договор") ? "done" : ""; }, Outcome::Complete, "Договор", 0},
        {"large", [=](ExtensionPart& part, int pipe) { return part.give(pipe, large) ? "done" : ""; }, Outcome::Complete, large, 0},
        {"empty", [](ExtensionPart&, int) { return "done"; }, Outcome::Empty, {}, 0},
        {"gone", [](ExtensionPart& part, int pipe) { part.give(pipe, "half"); return "gone"; }, Outcome::Gone, {}, 0},
        {"failed", [](ExtensionPart&, int) { return "failed"; }, Outcome::Gone, {}, 0},
        {"busy", [](ExtensionPart&, int) { return "busy"; }, Outcome::Gone, {}, 0},
        {"silent", [](ExtensionPart& part, int) { return wait(part, "cancelled"); }, Outcome::NoAnswer, {}, 1},
        {"silent after the first part", [](ExtensionPart& part, int pipe) { part.give(pipe, "x"); return wait(part, "cancelled"); }, Outcome::NoAnswer, {}, 1},
        {"a byte now and then", [](ExtensionPart& part, int pipe) {
            while (!part.isCancelled && part.give(pipe, "x"))
                std::this_thread::sleep_for(100ms);
            return "cancelled";
        }, Outcome::NoAnswer, {}, 1},
        {"too large", [](ExtensionPart& part, int pipe) { return part.give(pipe, QByteArray(9'000'000, 'x')) ? "done" : ""; }, Outcome::TooLarge, {}, 0},
        {"too large without end", [](ExtensionPart& part, int pipe) {
            while (!part.isCancelled && part.give(pipe, QByteArray(100'000, 'x')))
                std::this_thread::sleep_for(1ms);
            return "cancelled";
        }, Outcome::TooLarge, {}, 1},
        {"connection lost", [](ExtensionPart& part, int pipe) { part.give(pipe, "half"); part.leave(); return ""; }, Outcome::Gone, {}, 0},
        {"end without an answer", [](ExtensionPart& part, int pipe) { part.give(pipe, "x"); ::close(::dup(pipe)); return ""; }, Outcome::NoAnswer, {}, 1},
    }));
    INFO(name);
    Connected connected;
    CHECK((connected.source.offer().names == QList<QByteArray>{"a/b"}));
    connected.extension.part->reading = reading;
    QElapsedTimer clock;
    clock.start();
    const Content content = connected.source.read("a/b", 4'000'000, QDeadlineTimer(2'000));
    CHECK(content.outcome == outcome);
    CHECK((content.data == data)); // without printing it
    CHECK(clock.elapsed() < 1'900);
    if (name.starts_with("silent"))
        CHECK(clock.elapsed() < 1'200);
    CHECK(eventually([&] { return connected.extension.part->cancels == cancels; }, 1'000));
}

TEST_CASE("Reports of the extension")
{
    const RuntimeFolder runtime;
    QFile leftover(runtime.socket()); // of a recorder that was killed
    REQUIRE(leftover.open(QIODevice::WriteOnly));
    leftover.close();
    ExtensionSource source(quick);
    QStringList states;
    QObject::connect(&source, &ExtensionSource::stateChanged, &source, [&](const State& state) {
        states << QString::number(static_cast<int>(state.state)) + state.reason;
    });
    std::vector<Change> changes;
    source.setListener([&](const Change& change) { changes.push_back(change); });
    CHECK((source.state() == State{RecorderState::NotWorking, "waiting-for-extension"}));
    CHECK(QDBusConnection::sessionBus().interface()->isServiceRegistered("org.clip.Recorder"));

    PlayedExtension first(runtime.socket());
    first.hello();
    first.changed(1, true, false, {"a/b"});
    CHECK(eventually([&] { return changes.size() == 1; }));
    CHECK((source.state() == State{RecorderState::Recording, {}}));
    CHECK((changes.back().present && !changes.back().refill && changes.back().changes == 1 && !changes.back().program));

    QLocalSocket stranger; // that says nothing does not take the place of the extension
    stranger.connectToServer(runtime.socket());
    REQUIRE(stranger.waitForConnected(2'000));
    QTest::qWait(100);
    first.changed(3, false, false, {"a/c", "a/d"}, "org.example.Editor", "Invented\nEditor", {"org.example.Editor", "org.example.Other"});
    CHECK(eventually([&] { return changes.size() == 2; }));
    CHECK((source.offer().names == QList<QByteArray>{"a/c", "a/d"}));
    CHECK(changes.back().changes == 3);
    CHECK((changes.back().program == Program{"org.example.Editor", "Invented Editor"}));
    CHECK(changes.back().possible == QStringList{"org.example.Editor", "org.example.Other"});

    first.changed(1, false, true, {"a/c"});
    CHECK(eventually([&] { return changes.size() == 3; }));
    CHECK((changes.back().refill && changes.back().changes == 1 && changes.back().possible.isEmpty()));
    first.changed(1, true, true, {"a/c"}); // of an unknown original, so the reader must not take it
    CHECK(eventually([&] { return changes.size() == 4; }));
    CHECK((changes.back().refill && changes.back().present && changes.back().changes == 2));
    first.changed(1, false, false, {}); // the clipboard is empty
    CHECK(eventually([&] { return source.offer().names.isEmpty(); }));
    CHECK(changes.size() == 4);

    // The Shell was started again, and the old connection has not ended yet.
    PlayedExtension second(runtime.socket());
    second.hello();
    second.changed(1, true, false, {"a/e"});
    CHECK(eventually([&] { return changes.size() == 5; }));
    first.changed(1, false, false, {"a/f"});
    QTest::qWait(200);
    CHECK(changes.size() == 5);
    CHECK((source.state() == State{RecorderState::Recording, {}}));
    second.leave();
    CHECK(eventually([&] { return source.state().reason == u"waiting-for-extension"; }));
    CHECK(source.read("a/e", 100, QDeadlineTimer(1'000)).outcome == Outcome::Gone);

    PlayedExtension old(runtime.socket());
    old.hello(2);
    CHECK(eventually([&] { return source.state().reason == u"extension-version"; }));
    CHECK(states == QStringList{"1", "2waiting-for-extension", "1", "2waiting-for-extension", "2extension-version"});
}

TEST_CASE("Reports during a reading")
{
    Connected connected;
    connected.extension.part->reading = [](ExtensionPart&, int) { std::this_thread::sleep_for(300ms); return "gone"; };
    connected.extension.changed(2, false, false, {"a/c"});
    CHECK(connected.source.read("a/b", 100, QDeadlineTimer(2'000)).outcome == Outcome::Gone);
    CHECK((connected.source.offer().names == QList<QByteArray>{"a/b"}));
    CHECK(connected.extension.part->answers == 2); // to Hello and to the first report
    CHECK(eventually([&] { return connected.changes.size() == 2; }));
    CHECK((connected.source.offer().names == QList<QByteArray>{"a/c"}));
}

TEST_CASE("Connection is closed to others")
{
    const RuntimeFolder runtime;
    REQUIRE(QFile::setPermissions(runtime.folder(), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner | QFile::ReadOther | QFile::ExeOther));
    const ExtensionSource source;
    const auto ofOthers = QFile::ReadGroup | QFile::WriteGroup | QFile::ExeGroup | QFile::ReadOther | QFile::WriteOther | QFile::ExeOther;
    CHECK((QFileInfo(runtime.folder()).permissions() & ofOthers) == QFile::Permissions());

    const QByteArray method = GENERATE("ANONYMOUS 78", "EXTERNAL 3939393939"); // user 99999
    QLocalSocket client;
    client.connectToServer(runtime.socket());
    REQUIRE(client.waitForConnected(2'000));
    client.write(QByteArray("\0", 1) + "AUTH " + method + "\r\n");
    client.write("BEGIN\r\n"); // D-Bus lets an anonymous client say even this, and refuses it then
    CHECK(eventually([&] { return client.state() == QLocalSocket::UnconnectedState; }));
    CHECK(source.state().reason == u"waiting-for-extension");
}

TEST_CASE("Function the running extension does not know")
{
    const RuntimeFolder runtime;
    ReadingNotes notes;
    ExtensionSource source(quick);
    Reader reader(source, notes);
    reader.begin({});
    std::vector<ExtensionSource::Answer> answers;
    source.call("PastePlease", {1}, [&](ExtensionSource::Answer answer, const QVariantList&) { answers.push_back(answer); });
    CHECK(eventually([&] { return answers == std::vector{ExtensionSource::Answer::Failed}; })); // nobody is there

    PlayedExtension extension(runtime.socket());
    extension.part->reading = [](ExtensionPart& part, int pipe) { return part.give(pipe, "text") ? "done" : ""; };
    extension.hello();
    CHECK(eventually([&] { return source.state().state == RecorderState::Recording; }));
    source.call("PastePlease", {1}, [&](ExtensionSource::Answer answer, const QVariantList&) { answers.push_back(answer); });
    CHECK(eventually([&] { return answers.size() == 2; }));
    CHECK(answers.back() == ExtensionSource::Answer::NotUntilNextLogin);
    source.call("Cancel", {}, [&](ExtensionSource::Answer answer, const QVariantList&) { answers.push_back(answer); });
    CHECK(eventually([&] { return answers.size() == 3; }));
    CHECK(answers.back() == ExtensionSource::Answer::Done);

    extension.changed(1, false, false, {"text/plain"});
    CHECK(eventually([&] { return notes.results == QList<ReadingResult>{ReadingResult::Taken}; }));
    CHECK(notes.newest().formats.value(0).data == "text");
}
