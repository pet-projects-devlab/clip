#pragma once

#include <QElapsedTimer>
#include <QList>
#include <QString>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdio>
#include <functional>

namespace clip::test {

// Median of five runs in milliseconds, after one run that does not count.
inline double medianMs(const std::function<void()>& action)
{
    action();
    QList<double> times;
    for (int run = 0; run < 5; ++run) {
        QElapsedTimer clock;
        clock.start();
        action();
        times << static_cast<double>(clock.nsecsElapsed()) / 1e6;
    }
    std::ranges::sort(times);
    return times[2];
}

// ctest hides the output of a test that passes, so the table also goes into a file.
class Report {
public:
    explicit Report(const char* path) : m_file(std::fopen(path, "w")) { REQUIRE(m_file); }
    ~Report() { std::fclose(m_file); }
    void line(const QString& text)
    {
        std::puts(qUtf8Printable(text));
        std::fputs(qUtf8Printable(text + u'\n'), m_file);
        std::fflush(m_file);
    }

private:
    std::FILE* m_file;
};

} // namespace clip::test
