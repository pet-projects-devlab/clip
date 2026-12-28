#include "handover.hpp"

#include <QLocalServer>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

using namespace clip;
using namespace clip::handover;

namespace {

// Both ends of a socket, as clip and clip-recorder have them.
class Ends {
public:
    Ends()
    {
        REQUIRE(m_server.listen(m_folder.filePath("socket")));
        auto* socket = new QLocalSocket;
        socket->connectToServer(m_server.fullServerName());
        REQUIRE(m_server.waitForNewConnection(1'000));
        raw = socket;
        near = std::make_unique<Connection>(socket);
        far = std::make_unique<Connection>(m_server.nextPendingConnection());
        QObject::connect(far.get(), &Connection::received, far.get(), [this](const Message& message) { atFar << message; });
        QObject::connect(near.get(), &Connection::received, near.get(), [this](const Message& message) { atNear << message; });
        QObject::connect(far.get(), &Connection::closed, far.get(), [this] { ++closings; });
    }
    [[nodiscard]] static bool eventually(const std::function<bool()>& condition) { return QTest::qWaitFor(condition, 5'000); }

    QLocalSocket* raw = nullptr;
    std::unique_ptr<Connection> near;
    std::unique_ptr<Connection> far;
    QList<Message> atNear;
    QList<Message> atFar;
    int closings = 0;

private:
    QTemporaryDir m_folder;
    QLocalServer m_server;
};

QByteArray frame(quint32 length, const QByteArray& body)
{
    QByteArray bytes(4, Qt::Uninitialized);
    qToBigEndian(length, bytes.data());
    return bytes + body;
}

} // namespace

TEST_CASE("Hand-over messages survive the way")
{
    NewEntry full;
    full.formats = {{"text/plain;charset=utf-8", "Договор"}, {"text/html", QByteArray("<b>\xff\0</b>", 9)}, {"empty", ""}};
    full.files = {{"file:///home/u/%D0%B0.txt", false, 12, 34}, {"file:///gone", {}, {}, {}}, {"file:///folder", true, {}, 56}};
    full.program = Program{"org.kde.kate", "Kate"};
    full.imageSize = QSize(1600, 1200);
    full.copiedAtMs = 1'766'800'000'000;
    NewEntry small;
    small.formats = {{"text/plain", QByteArray(3'000'000, 'x')}}; // arrives in many pieces

    const QList<Message> messages{Hello{1, 4711},
                                  Welcome{1, true, "fingerprint", 2, true, true, true},
                                  State{RecorderState::NotWorking, "a-reason"},
                                  Reading{"fingerprint", Stage::Content, true},
                                  ReadingDone{ReadingResult::Failed},
                                  Copy{7, true, full},
                                  Copy{8, false, small},
                                  Settled{7},
                                  Problem{ProblemKind::TooLarge, 3},
                                  Pause{true},
                                  Finish{5'000},
                                  Ping{},
                                  Pong{},
                                  Goodbye{Farewell::GaveUp},
                                  AreYouCurrent{11},
                                  Current{11, 7, true},
                                  Rules{{"org.keepassxc.KeePassXC", "программа"}, 5 * 1024 * 1024, true, "5"},
                                  Naming{false},
                                  Problem{ProblemKind::TooEarly, 2},
                                  ReadingDone{ReadingResult::NotACopy}};
    Ends ends;
    for (const Message& message : messages) {
        ends.near->send(message);
        ends.far->send(message);
    }
    REQUIRE(Ends::eventually([&] { return ends.atFar.size() == messages.size() && ends.atNear.size() == messages.size(); }));
    CHECK((ends.atFar == messages));
    CHECK((ends.atNear == messages));
    CHECK(ends.near->isOfThisUser());

    // What was sent before closing still arrives.
    ends.near->send(Copy{9, false, small});
    ends.near->close();
    CHECK(Ends::eventually([&] { return ends.closings == 1; }));
    CHECK(ends.atFar.size() == messages.size() + 1);
}

TEST_CASE("Broken messages close the connection")
{
    const QByteArray ping = frameOf(Ping{});
    const QByteArray settled = frameOf(Settled{5});
    const auto [name, bytes] = GENERATE_COPY(table<std::string, QByteArray>({
        {"longer than allowed", frame(maxFrame + 1, "x")},
        {"empty", frame(0, "")},
        {"unknown type", frame(1, "\xf0")},
        {"cut field", frame(5, settled.mid(4, 5))},
        {"more than the fields", frame(static_cast<quint32>(settled.size()) - 4 + 1, settled.mid(4) + 'x')},
        {"unknown value", frame(2, frameOf(ReadingDone{ReadingResult::Failed}).mid(4, 1) + '\x63')},
        {"list without an end", frame(1 + 8 + 1 + 4, frameOf(Copy{}).mid(4, 1 + 8 + 1) + "\xff\xff\xff\xff")},
    }));
    INFO(name);
    Ends ends;
    ends.raw->write(ping + bytes + ping);
    CHECK(Ends::eventually([&] { return ends.closings == 1; }));
    CHECK((ends.atFar == QList<Message>{Ping{}})); // nothing after it counts
}

TEST_CASE("Connection that ends within a message")
{
    Ends ends;
    ends.raw->write(frameOf(Copy{1, false, {}}).chopped(3));
    ends.near->close();
    CHECK(Ends::eventually([&] { return ends.closings == 1; }));
    CHECK(ends.atFar.isEmpty());
}
