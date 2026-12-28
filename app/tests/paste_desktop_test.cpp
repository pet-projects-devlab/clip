#include "paste_fixture.hpp"

#include <catch2/generators/catch_generators.hpp>

#include <QElapsedTimer>

#include <csignal>

using namespace clip;
using namespace clip::test;

TEST_CASE("Test target takes a paste")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    Desktop desktop(isWayland);
    const QByteArrayList pressed{"down 37", "down 55", "up 55", "up 37"};
    SECTION("a text")
    {
        const Offering offer({"--text", "alpha"});
        PasteTarget target(desktop);
        desktop.press({"ctrl+v"});
        CHECK(target.gets("alpha"));
        CHECK(eventually([&] { return target.keys() == pressed; }));
        target.forget();
        desktop.press({"v"});
        CHECK(eventually([&] { return target.keys().size() == 2; }));
        CHECK(target.pasted().isEmpty());
    }
    SECTION("in an X11 program under KWin")
    {
        if (!isWayland)
            return;
        const Offering offer({"--text", "alpha"});
        PasteTarget target(desktop, {"--class", "XTerm"}, PasteTarget::X11InKWin);
        desktop.press({"ctrl+v"});
        CHECK(target.gets("alpha"));
    }
    SECTION("with the keys of a terminal")
    {
        const Offering offer({"--text", "alpha"});
        const auto [option, right, wrong] = GENERATE(table<QString, QString, QString>({
            {"--terminal", "ctrl+shift+v", "ctrl+v"}, {"--insert", "ctrl+shift+insert", "ctrl+shift+v"}}));
        PasteTarget target(desktop, {option});
        desktop.press({wrong});
        QTest::qWait(300);
        CHECK(target.pasted().isEmpty());
        desktop.press({right});
        CHECK(target.gets("alpha"));
    }
    SECTION("only what it takes")
    {
        const Offering offer({"--format", "text/plain=alpha", "--png", "20x10", "--files", "file:///tmp/one"});
        const auto [takes, format] = GENERATE(table<QString, QByteArray>({
            {"text", "text/plain"}, {"picture", "image/png"}, {"files", "text/uri-list"}, {"nothing", ""}}));
        PasteTarget target(desktop, {"--takes", takes});
        desktop.press({"ctrl+v"});
        REQUIRE(eventually([&] { return target.keys() == pressed; }));
        QTest::qWait(300);
        CHECK(target.pasted().size() == (format.isEmpty() ? 0 : 1));
        CHECK(target.pasted().value(0).startsWith(format));
    }
    SECTION("frozen, and slow")
    {
        const Offering offer({"--png", "20x10", "--size", "5"});
        const QString option = GENERATE(as<QString>(), "--freeze", "--slow");
        if (option == "--slow" && !isWayland)
            return; // there the owner does not wait for a slow reader
        PasteTarget target(desktop, {option, "1000", "--takes", "picture"});
        QElapsedTimer clock;
        clock.start();
        desktop.press({"ctrl+v"});
        REQUIRE(eventually([&] { return target.pasted().size() == 1; }, 10'000));
        CHECK(clock.elapsed() >= 1'000);
        CHECK(target.pasted().first().startsWith("image/png " + QByteArray::number(5 * 1024 * 1024)));
    }
    SECTION("protected")
    {
        PasteTarget open(desktop);
        PasteTarget closed(desktop, {"--protected"});
        const auto files = [](const PasteTarget& target) { return QDir(QStringLiteral("/proc/%1/fd").arg(target.pid())).entryList(QDir::Files | QDir::System); };
        CHECK_FALSE(files(open).isEmpty());
        CHECK(files(closed).isEmpty());
    }
    SECTION("greedy")
    {
        PasteTarget greedy(desktop, {"--greedy"});
        const Offering offer({"--text", "alpha"});
        REQUIRE(greedy.gets("alpha"));
        const int before = greedy.count("alpha");
        ::kill(static_cast<pid_t>(greedy.pid()), SIGUSR1);
        CHECK(eventually([&] { return greedy.count("alpha") > before; }));
    }
    SECTION("two windows")
    {
        PasteTarget target(desktop, {"--desktop-file", "org.example.other"});
        OtherProgram two(QStringLiteral(CLIP_TARGET), {"--windows", "2"});
        QByteArray said;
        const auto isLast = [&](const QByteArray& line) {
            said += two.output();
            return said.trimmed().endsWith(line);
        };
        REQUIRE(eventually([&] { return isLast("active"); }));
        for (const char* number : {"1", "2", "1"}) {
            desktop.activate(two.pid(), QByteArray("Secret title ") + number);
            CHECK(eventually([&] { return isLast(QByteArray(number) + ":active"); }));
        }
        target.activate();
        CHECK(target.becomesActive());
    }
}
