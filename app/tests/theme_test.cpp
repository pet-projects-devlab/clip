#include "icons.hpp"
#include "printing.hpp"
#include "theme.hpp"

#include <QImage>

#include <cmath>

using namespace clip::app;

namespace {

// WCAG 2: relative luminance and contrast.
double luminance(const QColor& colour)
{
    const auto part = [](double value) { return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4); };
    return 0.2126 * part(colour.redF()) + 0.7152 * part(colour.greenF()) + 0.0722 * part(colour.blueF());
}

double contrast(const QColor& a, const QColor& b)
{
    const double first = luminance(a), second = luminance(b);
    return (std::max(first, second) + 0.05) / (std::min(first, second) + 0.05);
}

} // namespace

TEST_CASE("Contrast of text and focus")
{
    CHECK(std::abs(contrast(Qt::white, Qt::black) - 21) < 0.01);
    CHECK(std::abs(contrast(QColor("#777777"), Qt::white) - 4.48) < 0.01);

    int texts = 0, rings = 0;
    for (const bool dark : {false, true}) {
        const Colours& colours = coloursOf(dark);
        for (const ColourPair& pair : colourPairs()) {
            INFO((dark ? "dark: " : "light: ") << pair.name);
            CHECK(contrast(colours.*pair.front, colours.*pair.back) >= (pair.isRing ? 3.0 : 4.5));
            ++(pair.isRing ? rings : texts);
        }
    }
    CHECK(texts >= 2 * 11);
    CHECK(rings >= 2 * 4);
}

TEST_CASE("Icons have the given colour and a sharp size")
{
    for (const Icon name : {Icon::Text, Icon::Link, Icon::Image, Icon::File, Icon::Search, Icon::Pin, Icon::Clock, Icon::Copy,
                            Icon::Trash, Icon::Chevron, Icon::Close, Icon::Warning}) {
        const QImage image = icon(name, QColor(200, 0, 0)).pixmap(QSize(24, 24), 2.0).toImage();
        INFO("icon " << static_cast<int>(name));
        CHECK(image.size() == QSize(48, 48));
        int drawn = 0;
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                const QColor pixel = image.pixelColor(x, y);
                if (pixel.alpha() == 255 && pixel.red() == 200 && pixel.green() == 0)
                    ++drawn;
            }
        }
        CHECK(drawn > 20);
    }
    CHECK_FALSE(programIcon().pixmap(32).toImage().isNull());
}
