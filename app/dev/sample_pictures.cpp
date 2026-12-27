#include "sample_pictures.hpp"

#include <QBuffer>
#include <QImage>
#include <QPainter>
#include <QPainterPath>

namespace clip::app {

namespace {

void shape(QPainter& painter, const QColor& colour, const QPolygonF& points)
{
    painter.setBrush(colour);
    painter.drawPolygon(points);
}

// 400 x 300
void drawLake(QPainter& painter)
{
    QLinearGradient sky(0, 0, 0, 215);
    sky.setColorAt(0, "#5f93bd");
    sky.setColorAt(1, "#f3cfa2");
    painter.fillRect(QRectF(0, 0, 400, 215), sky);
    painter.setBrush(QColor("#fdeec6"));
    painter.drawEllipse(QPointF(292, 128), 22, 22);
    shape(painter, "#6d7d92", {{0, 190}, {70, 100}, {118, 150}, {175, 70}, {250, 160}, {300, 125}, {400, 190}, {400, 220}, {0, 220}});
    shape(painter, "#f4f2ee", {{70, 100}, {54, 121}, {66, 117}, {72, 125}, {82, 113}});
    shape(painter, "#f4f2ee", {{175, 70}, {153, 101}, {166, 96}, {176, 105}, {186, 93}, {198, 101}});
    shape(painter, "#40584f", {{0, 185}, {60, 165}, {140, 196}, {230, 172}, {320, 200}, {400, 175}, {400, 220}, {0, 220}});
    QLinearGradient water(0, 215, 0, 300);
    water.setColorAt(0, "#e0b591");
    water.setColorAt(1, "#33607d");
    painter.fillRect(QRectF(0, 215, 400, 85), water);
    painter.setBrush(QColor("#f3dcae"));
    for (const QRectF& glint : {QRectF(230, 230, 110, 3), QRectF(250, 244, 70, 3), QRectF(262, 260, 46, 3)})
        painter.drawRect(glint);
    shape(painter, "#1f322e", {{0, 235}, {12, 210}, {24, 232}, {32, 196}, {46, 243}, {55, 224}, {70, 262}, {80, 245}, {94, 300}, {0, 300}});
    shape(painter, "#1f322e", {{400, 215}, {388, 190}, {374, 225}, {366, 205}, {350, 250}, {340, 238}, {324, 300}, {400, 300}});
}

// 480 x 270
void drawScreenshot(QPainter& painter)
{
    painter.fillRect(QRectF(0, 0, 480, 270), QColor("#dfe6ee"));
    painter.fillRect(QRectF(30, 20, 420, 230), Qt::white);
    painter.fillRect(QRectF(30, 20, 420, 24), QColor("#2f4058"));
    painter.fillRect(QRectF(30, 44, 90, 206), QColor("#eef1f5"));
    painter.setBrush(QColor("#b9c4d2"));
    for (int line = 0; line < 6; ++line)
        painter.drawRect(QRectF(42, 60 + 20 * line, 60 - line % 3 * 10, 7));
    const int heights[] = {60, 95, 80, 130, 90, 115};
    for (int bar = 0; bar < 6; ++bar)
        painter.fillRect(QRectF(150 + 46 * bar, 225 - heights[bar], 28, heights[bar]), QColor(bar == 3 ? "#d97f3a" : "#5f93bd"));
    painter.fillRect(QRectF(140, 60, 120, 10), QColor("#2f4058"));
}

// 270 x 585
void drawChat(QPainter& painter)
{
    painter.fillRect(QRectF(0, 0, 270, 585), QColor("#f3efe9"));
    painter.fillRect(QRectF(0, 0, 270, 64), QColor("#7a4f6d"));
    for (int i = 0; i < 7; ++i) {
        const bool isMine = i % 3 == 1;
        const double width = 130 + i * 37 % 70;
        painter.setBrush(QColor(isMine ? "#e6cfe0" : "#ffffff"));
        painter.drawRoundedRect(QRectF(isMine ? 254 - width : 16, 84 + i * 70, width, 52), 12, 12);
        painter.setBrush(QColor("#a596a0"));
        painter.drawRect(QRectF((isMine ? 254 - width : 16) + 14, 104 + i * 70, width - 40, 6));
    }
}

// 600 x 150
void drawScheme(QPainter& painter)
{
    painter.fillRect(QRectF(0, 0, 600, 150), QColor("#fbfaf6"));
    const char* const colours[] = {"#d6e8d8", "#f2dcbb", "#ccd9ee"};
    for (int box = 0; box < 3; ++box) {
        const double left = 30 + 200 * box;
        painter.setBrush(QColor(colours[box]));
        painter.drawRoundedRect(QRectF(left, 45, 140, 60), 8, 8);
        painter.fillRect(QRectF(left + 30, 70, 80, 9), QColor("#5b6470"));
        if (box < 2) {
            painter.fillRect(QRectF(left + 144, 73, 42, 4), QColor("#5b6470"));
            shape(painter, "#5b6470", {{left + 184, 66}, {left + 196, 75}, {left + 184, 84}});
        }
    }
}

// 100 x 100, on nothing
void drawLogo(QPainter& painter)
{
    painter.setBrush(QColor("#0b6e5b"));
    painter.drawEllipse(QRectF(6, 6, 88, 88));
    painter.setCompositionMode(QPainter::CompositionMode_Clear);
    painter.drawRoundedRect(QRectF(30, 30, 40, 8), 4, 4);
    painter.drawRoundedRect(QRectF(30, 46, 40, 8), 4, 4);
    painter.drawRoundedRect(QRectF(30, 62, 26, 8), 4, 4);
}

// 40 x 30
void drawDot(QPainter& painter)
{
    painter.fillRect(QRectF(0, 0, 40, 30), QColor("#ffffff"));
    painter.setBrush(QColor("#a4452f"));
    painter.drawEllipse(QRectF(10, 5, 20, 20));
}

} // namespace

QByteArray drawnPicture(SamplePicture picture, QSize size)
{
    QImage image(size, picture == SamplePicture::Logo ? QImage::Format_ARGB32 : QImage::Format_RGB32);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    const auto draw = [&](void (*what)(QPainter&), QSizeF drawnFor) {
        painter.scale(size.width() / drawnFor.width(), size.height() / drawnFor.height());
        what(painter);
    };
    switch (picture) {
    case SamplePicture::Lake: draw(drawLake, {400, 300}); break;
    case SamplePicture::Screenshot: draw(drawScreenshot, {480, 270}); break;
    case SamplePicture::Chat: draw(drawChat, {270, 585}); break;
    case SamplePicture::Scheme: draw(drawScheme, {600, 150}); break;
    case SamplePicture::Logo: draw(drawLogo, {100, 100}); break;
    case SamplePicture::Dot: draw(drawDot, {40, 30}); break;
    }
    painter.end();
    QByteArray data;
    QBuffer buffer(&data);
    image.save(&buffer, "png");
    return data;
}

} // namespace clip::app
