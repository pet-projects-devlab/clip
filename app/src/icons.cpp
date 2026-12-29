#include "icons.hpp"

#include <QFile>
#include <QHash>
#include <QIconEngine>
#include <QPainter>
#include <QSvgRenderer>

#include <memory>

// Must stand outside of any namespace.
static void loadResources()
{
    Q_INIT_RESOURCE(clip_icons);
}

namespace clip::app {

namespace {

QByteArray drawing(const QString& name)
{
    loadResources();
    QFile file(QStringLiteral(":/clip/icons/%1.svg").arg(name));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

class SvgEngine : public QIconEngine {
public:
    explicit SvgEngine(const QByteArray& svg) : m_svg(svg), m_renderer(std::make_shared<QSvgRenderer>(svg)) {}

    void paint(QPainter* painter, const QRect& area, QIcon::Mode, QIcon::State) override
    {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        m_renderer->render(painter, area);
        painter->restore();
    }
    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override
    {
        QPixmap pixmap(size);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        paint(&painter, pixmap.rect(), mode, state);
        return pixmap;
    }
    QIconEngine* clone() const override { return new SvgEngine(m_svg); }

private:
    QByteArray m_svg;
    std::shared_ptr<QSvgRenderer> m_renderer;
};

const char* fileName(Icon name)
{
    switch (name) {
    case Icon::Text: return "text";
    case Icon::Link: return "link";
    case Icon::Image: return "image";
    case Icon::File: return "file";
    case Icon::Search: return "search";
    case Icon::Pin: return "pin";
    case Icon::Clock: return "clock";
    case Icon::Copy: return "copy";
    case Icon::Trash: return "trash";
    case Icon::Chevron: return "chevron";
    case Icon::Close: return "close";
    case Icon::Warning: return "warning";
    case Icon::Pause: return "pause";
    case Icon::Resume: return "resume";
    case Icon::Menu: return "menu";
    case Icon::Save: return "save";
    case Icon::Open: return "open";
    case Icon::ShowInFolder: return "show-in-folder";
    case Icon::App: return "app";
    case Icon::Database: return "database";
    case Icon::Shield: return "shield";
    case Icon::Plus: return "plus";
    case Icon::Home: return "home";
    case Icon::Brush: return "brush";
    case Icon::Back: return "back";
    case Icon::Key: return "key";
    }
    Q_UNREACHABLE();
}

} // namespace

QIcon icon(Icon name, const QColor& colour)
{
    return QIcon(new SvgEngine(drawing(QString::fromLatin1(fileName(name))).replace("currentColor", colour.name().toLatin1())));
}

QIcon programIcon()
{
    return QIcon(new SvgEngine(drawing(QStringLiteral("program"))));
}

QIcon trayDrawing(const char* name)
{
    return QIcon(new SvgEngine(drawing(QString::fromLatin1(name))));
}

void drawShape(QPainter& painter, const QRectF& area, const QString& name)
{
    static QHash<QString, std::shared_ptr<QSvgRenderer>> renderers; // used for every row that is drawn
    std::shared_ptr<QSvgRenderer>& renderer = renderers[name];
    if (!renderer)
        renderer = std::make_shared<QSvgRenderer>(drawing(name));
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    renderer->render(&painter, area);
    painter.restore();
}

void drawChequered(QPainter& painter, const QRectF& area, int square)
{
    painter.save();
    painter.setClipRect(area, Qt::IntersectClip);
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.fillRect(area, QColor(0xff, 0xff, 0xff));
    for (int row = 0; row * square < area.height(); ++row) {
        for (int column = row % 2; column * square < area.width(); column += 2)
            painter.fillRect(QRectF(area.left() + column * square, area.top() + row * square, square, square), QColor(0xe6, 0xeb, 0xe9));
    }
    painter.restore();
}

} // namespace clip::app
