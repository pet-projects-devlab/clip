#include "program_icons.hpp"

#include <QApplication>
#include <QFileInfo>
#include <QImageReader>
#include <QPainter>
#include <QPromise>
#include <QSvgRenderer>
#include <QThreadPool>

#include <cmath>

namespace clip::app {

namespace {

constexpr qint64 largestFile = 1024 * 1024;
constexpr int largestSide = 2'048;

// In the middle of a square of this size, null if there is nothing to show.
QPixmap inSquare(const QPixmap& picture, int size)
{
    if (picture.isNull() || (picture.width() == size && picture.height() == size))
        return picture;
    QPixmap square(size, size);
    square.fill(Qt::transparent);
    QPainter painter(&square);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    QSizeF shown = picture.size();
    if (shown.width() > size || shown.height() > size)
        shown.scale(size, size, Qt::KeepAspectRatio);
    painter.drawPixmap(QRectF((size - shown.width()) / 2, (size - shown.height()) / 2, shown.width(), shown.height()), picture, picture.rect());
    return square;
}

QPixmap fromFile(const QString& path, int size)
{
    const QFileInfo file(path);
    const QString ending = file.suffix().toLower();
    if (!file.isFile() || file.size() > largestFile)
        return {};
    if (ending == u"svg") {
        QSvgRenderer renderer(path);
        if (!renderer.isValid())
            return {};
        renderer.setAspectRatioMode(Qt::KeepAspectRatio);
        QPixmap picture(size, size);
        picture.fill(Qt::transparent);
        QPainter painter(&picture);
        renderer.render(&painter);
        return picture;
    }
    if (ending != u"png" && ending != u"xpm")
        return {};
    QImageReader reader(path, ending.toLatin1());
    if (const QSize whole = reader.size(); whole.width() > largestSide || whole.height() > largestSide)
        return {};
    return QPixmap::fromImage(reader.read());
}

QPixmap pictureOf(const QString& icon, int size)
{
    if (icon.startsWith(u'/'))
        return inSquare(fromFile(icon, size), size);
    if (icon.isEmpty() || icon.contains(u'/'))
        return {};
    const QIcon themed = QIcon::fromTheme(icon);
    return themed.isNull() ? QPixmap() : inSquare(themed.pixmap(QSize(size, size), 1.0), size);
}

} // namespace

ProgramIcons::ProgramIcons(Read read, QObject* parent) : QObject(parent), m_read(std::move(read)), m_theme(QIcon::themeName())
{
    connect(&m_reading, &QFutureWatcherBase::finished, this, [this] {
        const bool isFirst = !m_entries;
        m_entries = m_reading.result();
        emit entriesRead();
        if (isFirst) {
            m_next.start(); // what has been asked for meanwhile
            return;
        }
        m_pictures.clear();
        m_queue.clear();
        noteChange(); // whoever draws asks again
    });
    m_next.setInterval(0);
    connect(&m_next, &QTimer::timeout, this, &ProgramIcons::lookUpNext);
    m_tell.setSingleShot(true);
    m_tell.setInterval(50);
    connect(&m_tell, &QTimer::timeout, this, &ProgramIcons::changed);
}

void ProgramIcons::readEntries()
{
    if (m_reading.isRunning())
        return;
    // It may take longer than this object lives, so it shares nothing with it.
    const auto promise = std::make_shared<QPromise<recorder::DesktopEntries>>();
    promise->start();
    m_reading.setFuture(promise->future());
    QThreadPool::globalInstance()->start([promise, read = m_read] {
        promise->addResult(read());
        promise->finish();
    });
}

void ProgramIcons::prepare()
{
    if (!m_entries)
        readEntries();
}

void ProgramIcons::refresh()
{
    const QString theme = QIcon::themeName();
    if (m_entries && (m_entries->isOutdated() || theme != m_theme))
        readEntries();
    m_theme = theme;
}

const QPixmap& ProgramIcons::picture(const Program& program, int size)
{
    const Wanted wanted{program.id, size};
    const auto known = m_pictures.constFind(wanted);
    if (known != m_pictures.cend())
        return *known;
    if (!m_entries)
        readEntries(); // asked for again when they are there
    m_queue << wanted;
    if (m_entries)
        m_next.start();
    return *m_pictures.insert(wanted, QPixmap());
}

void ProgramIcons::lookUpNext()
{
    if (m_queue.isEmpty()) {
        m_next.stop();
        return;
    }
    const Wanted wanted = m_queue.takeFirst();
    if (const recorder::DesktopEntry* entry = m_entries->find(wanted.id, wanted.id))
        m_pictures[wanted] = pictureOf(entry->icon, wanted.size);
    noteChange();
}

void ProgramIcons::noteChange()
{
    if (!m_tell.isActive())
        m_tell.start();
}

void ProgramIcons::draw(QPainter& painter, const QRectF& area, const Program& program, const QColor& neutral)
{
    const double scale = painter.deviceTransform().m11();
    const QPixmap& shown = picture(program, qRound(area.width() * scale));
    if (shown.isNull()) {
        icon(Icon::App, neutral).paint(&painter, area.toAlignedRect());
        return;
    }
    // Exactly in the raster of the screen.
    const QPointF corner = painter.deviceTransform().map(area.topLeft());
    const QPointF moved(std::round(corner.x()) - corner.x(), std::round(corner.y()) - corner.y());
    painter.drawPixmap(QRectF(area.topLeft() + moved / scale, QSizeF(shown.size()) / scale), shown, QRectF(shown.rect()));
}

QIcon ProgramIcons::iconOf(const Program& program, int size, qreal scale, const QColor& neutral)
{
    QPixmap shown = picture(program, qRound(size * scale));
    if (shown.isNull())
        return icon(Icon::App, neutral);
    shown.setDevicePixelRatio(scale);
    return QIcon(shown);
}

ProgramSymbol::ProgramSymbol(const QString& name, ProgramIcons& icons, double size, QWidget* parent)
    : QWidget(parent), m_icons(icons), m_size(size), m_look(false, QApplication::font())
{
    setObjectName(name);
    setFixedSize(m_look.px(size), m_look.px(size));
    connect(&icons, &ProgramIcons::changed, this, qOverload<>(&QWidget::update));
    hide();
}

void ProgramSymbol::show(const std::optional<Program>& program, const QString& meaning)
{
    m_program = program;
    setToolTip(program ? QStringLiteral("<qt>%1</qt>").arg(meaning.toHtmlEscaped()) : QString());
    setAccessibleName(program ? meaning : QString());
    setVisible(program.has_value());
    update();
}

void ProgramSymbol::setLook(const Look& look)
{
    m_look = look;
    setFixedSize(look.px(m_size), look.px(m_size));
    update();
}

void ProgramSymbol::paintEvent(QPaintEvent*)
{
    if (!m_program)
        return;
    QPainter painter(this);
    m_icons.draw(painter, QRectF(rect()), *m_program, m_look.colours().mute);
}

} // namespace clip::app
