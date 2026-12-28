#pragma once

#include <QTest>

// Used by the tests of the recorder and of the window.
namespace clip::test {

template <class Condition>
[[nodiscard]] bool eventually(Condition condition, int ms = 5'000)
{
    return QTest::qWaitFor(condition, ms);
}

} // namespace clip::test
