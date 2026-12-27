#include "marked_text.hpp"

#include "clip/text_match.hpp"

#include <QApplication>
#include <QPainter>
#include <QTextLayout>

#include <cmath>

namespace clip::app {

namespace {

// The marks for the part from `start` that is `length` long. They are found in the whole text, so that a word that is
// cut keeps the mark on what is left of it.
QList<QTextLayout::FormatRange> marksIn(const QString& text, const QString& words, qsizetype start, qsizetype length, const Colours& colours,
                                        qsizetype searchable = std::numeric_limits<qsizetype>::max())
{
    QList<QTextLayout::FormatRange> marks;
    QTextCharFormat mark;
    mark.setBackground(colours.mark);
    for (const Match& match : matches(text.first(std::min(searchable, text.size())), words)) {
        const qsizetype first = std::max(match.start, start), end = std::min(match.start + match.length, start + length);
        if (first < end)
            marks << QTextLayout::FormatRange{static_cast<int>(first - start), static_cast<int>(end - first), mark};
    }
    return marks;
}

QTextOption option(QTextOption::WrapMode wrapping)
{
    QTextOption option(Qt::AlignLeft | Qt::AlignAbsolute); // also a name written from right to left stands at the left
    option.setWrapMode(wrapping);
    return option;
}

void drawPart(QPainter& painter, const QRectF& area, const QString& text, const QString& words, qsizetype start, const QFont& font,
              const Colours& colours, const QColor& ink, qsizetype searchable = std::numeric_limits<qsizetype>::max())
{
    const QString part = text.sliced(start);
    const QString shown = QFontMetricsF(font).elidedText(part, Qt::ElideRight, area.width());
    QTextLayout layout(shown, font, painter.device());
    layout.setTextOption(option(QTextOption::NoWrap));
    layout.setFormats(marksIn(text, words, start, shown == part ? part.size() : std::max<qsizetype>(shown.size() - 1, 0), colours, searchable));
    layout.beginLayout();
    QTextLine line = layout.createLine();
    if (line.isValid())
        line.setLineWidth(area.width());
    layout.endLayout();
    painter.setPen(ink);
    layout.draw(&painter, QPointF(area.left(), area.top() + (area.height() - (line.isValid() ? line.height() : 0)) / 2));
}

} // namespace

void drawMarkedLine(QPainter& painter, const QRect& area, const QString& text, const QString& words, const QFont& font,
                    const Colours& colours, const QColor& ink, qsizetype searchable)
{
    drawPart(painter, area, text, words, 0, font, colours, ink, searchable);
}

MarkedText::MarkedText(const QString& name, double size, QFont::Weight weight, int mostLines, QWidget* parent)
    : QWidget(parent), m_size(size), m_weight(weight), m_mostLines(mostLines), m_look(false, QApplication::font())
{
    setObjectName(name);
    QSizePolicy policy(QSizePolicy::Ignored, QSizePolicy::Fixed); // a long name must not make the window wider
    policy.setHeightForWidth(true);
    setSizePolicy(policy);
}

void MarkedText::setText(const QString& text, const QString& words)
{
    m_text = text;
    m_words = words;
    setAccessibleName(text);
    setToolTip({});
    updateGeometry();
    update();
}

void MarkedText::setLook(const Look& look)
{
    m_look = look;
    updateGeometry();
    update();
}

MarkedText::Broken MarkedText::broken(QTextLayout& layout, int width) const
{
    layout.setTextOption(option(QTextOption::WrapAtWordBoundaryOrAnywhere));
    Broken result;
    int lines = 0;
    layout.beginLayout();
    for (QTextLine line = layout.createLine(); line.isValid(); line = layout.createLine()) {
        if (++lines > m_mostLines) {
            result.isCut = true;
            break;
        }
        line.setLineWidth(std::max(width, 1));
        line.setPosition(QPointF(0, (lines - 1) * QFontMetricsF(layout.font()).height()));
        result.lines = lines;
        result.last = line.textStart();
    }
    layout.endLayout();
    return result;
}

int MarkedText::heightForWidth(int width) const
{
    QTextLayout layout(m_text, textFont());
    return static_cast<int>(std::ceil(broken(layout, width).lines * QFontMetricsF(textFont()).height()));
}

QSize MarkedText::sizeHint() const
{
    return {QFontMetrics(textFont()).horizontalAdvance(m_text), heightForWidth(width())};
}

QSize MarkedText::minimumSizeHint() const
{
    return {0, QFontMetrics(textFont()).height()};
}

void MarkedText::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    const QFont font = textFont();
    const Colours& colours = m_look.colours();
    const double height = QFontMetricsF(font).height();
    QTextLayout layout(m_text, font, this);
    layout.setFormats(marksIn(m_text, m_words, 0, m_text.size(), colours));
    const Broken result = broken(layout, width());
    // As many lines as there is room for.
    const int lines = std::clamp(static_cast<int>((this->height() + 1) / height), 1, result.lines);
    const bool isCut = result.isCut || lines < result.lines;
    painter.setPen(colours.ink);
    for (int line = 0; line < (isCut ? lines - 1 : lines) && line < layout.lineCount(); ++line)
        layout.lineAt(line).draw(&painter, {});
    if (isCut)
        drawPart(painter, QRectF(0, (lines - 1) * height, width(), height), m_text, m_words, layout.lineAt(lines - 1).textStart(), font, colours, colours.ink);
    if (const QString tip = isCut ? QStringLiteral("<qt>%1</qt>").arg(m_text.toHtmlEscaped()) : QString(); tip != toolTip())
        setToolTip(tip);
}

} // namespace clip::app
