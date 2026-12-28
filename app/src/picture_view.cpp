#include "picture_view.hpp"

#include <QApplication>
#include <QBoxLayout>
#include <QPainter>
#include <QPainterPath>

namespace clip::app {

QRectF fitted(QSize picture, const QRectF& area, double scale)
{
    QSizeF size = QSizeF(picture) / scale;
    if (size.width() > area.width() || size.height() > area.height())
        size.scale(area.size(), Qt::KeepAspectRatio);
    size = size.expandedTo(QSizeF(1, 1) / scale); // of a very narrow one something stays
    return QRectF(area.center() - QPointF(size.width(), size.height()) / 2, size);
}

PictureView::PictureView(const Wording& wording, QWidget* parent)
    : QWidget(parent), m_wording(wording), m_look(false, QApplication::font()),
      m_symbol(new Symbol(Icon::Image, &Colours::mute, 36)), m_note(new Label(QStringLiteral("pictureNote"), 14, &Colours::mute))
{
    setObjectName(QStringLiteral("picture"));
    setLeastSize(this, 0, 110);
    auto* rows = new QVBoxLayout(this);
    setMeasures(rows, {16, 12, 16, 12}, 10);
    m_note->setAlignment(Qt::AlignCenter);
    m_note->setWordWrap(true);
    m_symbol->setObjectName(QStringLiteral("pictureSymbol"));
    rows->addStretch();
    rows->addWidget(m_symbol, 0, Qt::AlignHCenter);
    rows->addWidget(m_note);
    rows->addStretch();
    m_patience.setSingleShot(true);
    m_patience.setInterval(300);
    connect(&m_patience, &QTimer::timeout, this, [this] { say(&text::loading); });
    m_wording.keep(this, [this] {
        setAccessibleName(m_wording(text::kindPicture));
        say(m_sentence);
    });
    clear();
}

void PictureView::say(const Text* sentence)
{
    m_sentence = sentence;
    m_note->setText(sentence ? m_wording(*sentence) : QString());
    m_note->setVisible(sentence);
}

void PictureView::clear()
{
    m_patience.stop();
    m_picture = {};
    m_reduced = {};
    m_symbol->hide();
    say(nullptr);
    update();
}

void PictureView::expect()
{
    clear();
    m_patience.start();
}

void PictureView::setPicture(const QImage& picture)
{
    clear();
    m_picture = picture;
    if (!picture.isNull())
        return;
    say(&text::cannotShowPicture);
    m_symbol->show();
}

void PictureView::setLook(const Look& look)
{
    m_look = look;
    update();
}

QRectF PictureView::pictureArea() const
{
    const double most = std::min(width(), height()) / 10.0;
    const double space = std::clamp<double>(most, m_look.px(12), std::max(m_look.px(12), m_look.px(40)));
    QRectF area = fitted(m_picture.size(), QRectF(rect()).adjusted(space, space, -space, -space), devicePixelRatioF());
    // In the raster of the screen, or an unreduced picture would be blurred.
    const double scale = devicePixelRatioF();
    area.moveTopLeft(QPointF(std::round(area.left() * scale), std::round(area.top() * scale)) / scale);
    return area;
}

void PictureView::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(m_look.colours().line, 1));
    painter.setBrush(m_look.colours().side);
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), m_look.px(8), m_look.px(8));
    if (m_picture.isNull())
        return;
    const QRectF area = pictureArea();
    const QSize pixels = (area.size() * devicePixelRatioF()).toSize().expandedTo({1, 1});
    if (m_reduced.size() != pixels)
        m_reduced = QPixmap::fromImage(pixels == m_picture.size() ? m_picture : m_picture.scaled(pixels, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
    QPainterPath shape;
    shape.addRoundedRect(area, m_look.px(4), m_look.px(4));
    painter.setClipPath(shape);
    if (m_reduced.hasAlphaChannel())
        drawChequered(painter, area, m_look.px(8));
    painter.drawPixmap(area, m_reduced, QRectF(m_reduced.rect()));
}

} // namespace clip::app
