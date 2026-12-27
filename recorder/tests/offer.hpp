#pragma once

#include <QByteArray>
#include <QProcess>
#include <QStringList>
#include <QTest>

#include "history_fixture.hpp" // readable values

#include <catch2/catch_test_macros.hpp>

template <>
struct Catch::StringMaker<QStringList> {
    static std::string convert(const QStringList& texts) { return "[" + texts.join(QStringLiteral(" | ")).toStdString() + "]"; }
};
template <>
struct Catch::StringMaker<QByteArrayList> {
    static std::string convert(const QByteArrayList& texts) { return "[" + texts.join(" | ").toStdString() + "]"; }
};

namespace clip::test {

template <class Condition>
[[nodiscard]] bool eventually(Condition condition, int ms = 5'000)
{
    return QTest::qWaitFor(condition, ms);
}

// clip-offer with these options. It offers its content until it is replaced or this object is gone.
class Offering {
public:
    explicit Offering(const QStringList& options)
    {
        m_process.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        m_process.start(QStringLiteral(CLIP_OFFER), options);
        // One that waits for a key has nothing to offer yet.
        const QByteArray sign = options.contains(QStringLiteral("--on-key")) ? "shown" : "offered";
        REQUIRE(eventually([&] { return lines().contains(sign); }, 10'000));
    }
    ~Offering() { close(); }
    void close()
    {
        m_process.kill();
        m_process.waitForFinished();
    }

    // As if the key were pressed in its window.
    void copy()
    {
        const int before = offers();
        m_process.write("\n");
        REQUIRE(eventually([&] { return offers() > before; }));
    }

    // Its X11 window goes on as that of another program.
    void rename(const QByteArray& id)
    {
        m_process.write("id " + id + "\n");
        QTest::qWait(1'000);
    }

    int offers() { return static_cast<int>(lines().count("offered")); }
    // The formats that somebody has asked for, in this order.
    QByteArrayList requests()
    {
        QByteArrayList result = lines();
        result.removeAll("offered");
        result.removeAll("shown");
        return result;
    }
    bool hasEnded() { return m_process.state() == QProcess::NotRunning; }

private:
    QByteArrayList lines()
    {
        QCoreApplication::processEvents();
        m_output += m_process.readAllStandardOutput();
        QByteArrayList result = m_output.split('\n');
        result.removeLast();
        return result;
    }
    QProcess m_process;
    QByteArray m_output;
};

} // namespace clip::test
