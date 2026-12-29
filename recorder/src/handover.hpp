#pragma once

#include "clip/history_store.hpp"

#include <QLatin1StringView>
#include <QLocalSocket>
#include <QObject>

#include <optional>
#include <variant>

// What clip and clip-recorder say to each other over their private socket.
namespace clip::handover {

// Of the messages. A later version must still read Copy as it is here, because after an update a recorder that is
// still running hands over what it has.
inline constexpr quint32 protocolVersion = 3;
inline constexpr quint32 maxFrame = 80 * 1024 * 1024;

enum class Stage : quint8 { Mark = 1, Content };
enum class ReadingResult : quint8 {
    Taken = 1,
    Nothing,
    Failed,
    KeptOut,
    NotACopy // Clip's own, or Klipper's copy of a selection
};
enum class RecorderState : quint8 { Recording = 1, NotWorking, Unsupported };
enum class ProblemKind : quint8 {
    TooLarge = 1,
    FormattingLeftOut,
    NoAnswer,
    Loop,
    Lost,
    TooEarly // replaced or gone before the rules came
};
enum class Farewell : quint8 {
    Ended = 1, // as it was asked to
    GaveUp     // the recorder cannot get out of a reading; start another one
};

// From the recorder.
struct Hello {
    quint32 version = protocolVersion;
    qint64 pid = 0;
    bool operator==(const Hello&) const = default;
};
// The reason of a recorder that works, but without names of programs, because Clip was built for another Qt.
inline constexpr QLatin1StringView otherQt{"other-qt"};

struct State {
    RecorderState state = RecorderState::Recording;
    QString reason; // a code, empty if there is nothing more to say
    bool operator==(const State&) const = default;
};
struct Reading { // begins, or goes on with the next stage
    QByteArray fingerprint; // of the offered names, without content
    Stage stage = Stage::Mark;
    bool isPresent = false; // it was there already when the recorder started
    bool operator==(const Reading&) const = default;
};
struct ReadingDone {
    ReadingResult result = ReadingResult::Nothing;
    bool operator==(const ReadingDone&) const = default;
};
struct Copy {
    quint64 number = 0;
    bool onlyIfNew = false; // it was there already when the recorder started
    NewEntry entry;
    bool operator==(const Copy&) const = default;
};
struct Problem {
    ProblemKind kind = ProblemKind::NoAnswer;
    quint32 count = 1;
    bool operator==(const Problem&) const = default;
};

// From clip.
struct Welcome {
    quint32 version = protocolVersion;
    bool paused = false;
    QByteArray fingerprint = {}; // of the content whose last reading failed or that was kept out, else empty
    quint8 tries = 0;       // how often it was tried
    bool keptOut = false;
    bool isReported = false; // that it could not be read, or not completely
    bool isLogin = false;    // the desktop may put back what the last session had on the clipboard
    bool operator==(const Welcome&) const = default;
};
struct Settled { // saved, or given up for good
    quint64 number = 0;
    bool operator==(const Settled&) const = default;
};
struct Pause {
    bool on = false;
    bool operator==(const Pause&) const = default;
};
struct Finish { // read no more, hand over what waits, then end
    qint32 milliseconds = 0;
    bool operator==(const Finish&) const = default;
};

struct AreYouCurrent { // which copy is on the clipboard now?
    quint64 number = 0; // of the question
    bool operator==(const AreYouCurrent&) const = default;
};

// From the recorder, behind every copy from before.
struct Current {
    quint64 number = 0; // of the question
    quint64 copy = 0;   // 0: none that clip has got, or it is not certain
    bool isRefillUnread = false; // the desktop has put it back, and it must not be read to find out
    bool operator==(const Current&) const = default;
};

// From both.
struct Ping {
    bool operator==(const Ping&) const = default;
};
struct Pong { // everything before the Ping has arrived
    bool operator==(const Pong&) const = default;
};
struct Goodbye { // the end is intended
    Farewell reason = Farewell::Ended;
    bool operator==(const Goodbye&) const = default;
};

// From clip: what is not to be read. It comes before Welcome and at every change, and only to a recorder of the same version.
// Without it a recorder reads nothing.
struct Rules {
    QStringList excluded = {}; // ids of programs, without regard to case
    qint64 maxBytes = 64 * 1024 * 1024; // of one copy
    // Whether what Klipper puts back may ever be read. Not once a copy of an excluded program may be among it.
    bool areRefillsRead = false;
    QByteArray login = {}; // what notes of this login contain
    bool operator==(const Rules&) const = default;
};

// From the recorder.
struct Naming { // whether it can tell which program a copy comes from
    bool isWorking = true;
    bool operator==(const Naming&) const = default;
};

// The place of a type here is its number on the wire, so new ones go to the end.
using Message = std::variant<Hello, Welcome, State, Reading, ReadingDone, Copy, Settled, Problem, Pause, Finish, Ping, Pong, Goodbye,
                             AreYouCurrent, Current, Rules, Naming>;

// The bytes on the wire: the length of the rest, the type, the fields.
QByteArray frameOf(const Message& message);

// The place of the socket; its folder belongs to the user alone.
QString socketPath();

// One end of the socket. Whatever is broken, too long or unknown closes the connection.
class Connection : public QObject {
    Q_OBJECT
public:
    explicit Connection(QLocalSocket* socket, QObject* parent = nullptr); // takes the socket over
    ~Connection() override;

    void send(const Message& message);
    // Closes after everything sent has been written.
    void close();
    void waitUntilWritten();
    bool isOfThisUser() const;
    // Whether everything sent has left this process.
    bool isWritten() const { return m_socket->bytesToWrite() == 0; }

signals:
    void received(const clip::handover::Message& message);
    void closed();

private:
    void read();
    void end();

    QLocalSocket* const m_socket;
    bool m_hasEnded = false;
};

} // namespace clip::handover
