#include "late_readers.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <functional>
#include <string>

using clip::app::LateReaders;
using State = LateReaders::State;

TEST_CASE("Late readers are noticed")
{
    struct Row {
        std::string name;
        std::function<void(LateReaders&)> events;
        qint64 now;
        State expected;
    };
    const auto [name, events, now, expected] = GENERATE(values<Row>({
        {"nothing has been offered", [](LateReaders&) {}, 5'000, State::Unknown},
        {"request without an entry of Clip", [](LateReaders& all) { all.request(10, false); }, 5'000, State::Unknown},
        {"before the second is over", [](LateReaders& all) { all.offered(0); }, 999, State::Unknown},
        {"nobody has asked for a second", [](LateReaders& all) { all.offered(0); }, 1'000, State::Nobody},
        {"GNOME itself asks at once", [](LateReaders& all) { all.offered(0); all.request(50, false); }, 1'000, State::Nobody},
        {"another one asks later", [](LateReaders& all) { all.offered(0); all.request(51, false); }, 51, State::Somebody},
        {"at the end of the second", [](LateReaders& all) { all.offered(0); all.request(999, false); }, 1'000, State::Somebody},
        {"after the second", [](LateReaders& all) { all.offered(0); all.request(1'000, false); }, 1'000, State::Nobody},
        {"the program that is pasted into", [](LateReaders& all) { all.offered(0); all.request(200, true); }, 1'000, State::Nobody},
        {"both", [](LateReaders& all) { all.offered(0); all.request(200, true); all.request(300, false); }, 1'000, State::Somebody},
        {"paste that cannot be told apart", [](LateReaders& all) { all.offered(0); all.ambiguous(); all.request(200, false); }, 2'000, State::Unknown},
        {"another program copies within the second", [](LateReaders& all) { all.offered(0); all.lost(900); }, 2'000, State::Unknown},
        {"request after another program has copied", [](LateReaders& all) { all.offered(0); all.lost(100); all.request(200, false); }, 2'000, State::Unknown},
        {"another program copies after the second", [](LateReaders& all) { all.offered(0); all.lost(1'000); }, 1'000, State::Nobody},
        {"the next entry comes within the second", [](LateReaders& all) { all.offered(0); all.offered(900); }, 1'800, State::Unknown},
        {"the time counts from the last entry", [](LateReaders& all) { all.offered(0); all.offered(900); all.request(940, false); }, 1'900, State::Nobody},
        {"the next entry comes after the second", [](LateReaders& all) { all.offered(0); all.offered(1'000); }, 1'000, State::Nobody},
        {"a paste that cannot be told apart leaves what is known", [](LateReaders& all) { all.offered(0); all.offered(2'000); all.ambiguous(); all.request(2'200, false); }, 5'000, State::Nobody},
        {"somebody comes after nobody", [](LateReaders& all) { all.offered(0); all.offered(2'000); all.request(2'300, false); }, 5'000, State::Somebody},
        {"once seen it stays", [](LateReaders& all) { all.offered(0); all.request(300, false); all.offered(5'000); }, 9'000, State::Somebody},
    }));
    INFO(name);
    LateReaders readers;
    events(readers);
    CHECK(readers.state(now) == expected);
}
