#include "appearance.hpp"
#include "printing.hpp"
#include "theme.hpp"
#include "window_fixture.hpp"

#include <QScopeGuard>
#include <QSignalSpy>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

TEST_CASE("Chosen theme stays")
{
    WindowTest test;
    prepare(test.file, [](HistoryStore& store) { REQUIRE(store.add(textCopy("text"))); });
    test.scheme.set(Qt::ColorScheme::Light);
    test.open();
    QSignalSpy changed(&test.scheme, &AppearanceSource::changed);
    const auto check = [&](bool dark, int changes) {
        CHECK(test.scheme.isDark() == dark);
        CHECK(test.scheme.look().isDark() == dark);
        CHECK(test.view()->palette().color(QPalette::Window) == coloursOf(dark).win);
        CHECK(changed.size() == changes);
    };
    test.scheme.choose({.theme = Theme::Dark});
    check(true, 1);
    test.scheme.set(Qt::ColorScheme::Dark);
    check(true, 1);
    test.scheme.set(Qt::ColorScheme::Light);
    check(true, 1);
    test.scheme.choose({.theme = Theme::Light});
    check(false, 2);
    test.scheme.set(Qt::ColorScheme::Dark);
    check(false, 2);
    test.scheme.choose({});
    check(true, 3);

    test.scheme.choose({}); // nothing else than before
    check(true, 3);
    test.scheme.choose({.density = Density::Compact}); // of the same theme
    check(true, 4);
    CHECK((test.scheme.chosen() == Appearance{.density = Density::Compact}));
}

TEST_CASE("Text sizes follow the font of the system")
{
    const QFont before = QApplication::font();
    const auto restore = qScopeGuard([&] { QApplication::setFont(before); });
    struct Expected { int system, small, normal, large; };
    for (const auto& [system, small, normal, large] : {Expected{10, 9, 10, 12}, {13, 12, 13, 16}, {15, 14, 15, 18}, {20, 18, 20, 24}}) {
        QFont font = before;
        font.setPixelSize(system);
        QApplication::setFont(font);
        for (const auto& [size, title] : {std::pair(TextSize::Small, small), {TextSize::Normal, normal}, {TextSize::Large, large}}) {
            CAPTURE(system, static_cast<int>(size));
            AppearanceSource source;
            source.choose({.textSize = size});
            CHECK(source.look().font(15).pixelSize() == title);
            CHECK(source.look().px(15) == title);
            CHECK(source.look().font(12).pixelSize() >= 9);
        }
    }
}
