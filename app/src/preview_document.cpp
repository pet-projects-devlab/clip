#include "preview_document.hpp"
#include "icons.hpp"

#include <QAbstractTextDocumentLayout>
#include <QFontDatabase>
#include <QMimeData>
#include <QPainter>
#include <QSet>
#include <QStringDecoder>
#include <QTextBlock>
#include <QTextList>
#include <QTextTable>

#include <algorithm>

namespace clip::app {

namespace {

constexpr qsizetype shownCharacters = 100'000;
constexpr qsizetype longPiece = 2'000;         // without a place to break the line
constexpr qsizetype shownInLongPieces = 20'000; // Qt's time for one grows with the square of its length
constexpr qsizetype maxFormattingBytes = 300'000;
constexpr int maxTables = 500;
constexpr std::size_t maxTableDepth = 8;
constexpr qint64 maxCells = 1'000; // those of inner tables count double for every level
constexpr int maxTags = 20'000;
constexpr int maxDepth = 100;
constexpr int maxListItems = 2'000;
constexpr int maxPictures = 1'000;

// Stands for every picture. Qt's own handler looks for the named file on disk, even if the document has refused it.
class PictureMark : public QObject, public QTextObjectInterface {
    Q_OBJECT
    Q_INTERFACES(QTextObjectInterface)
public:
    PictureMark(const Look& look, QObject* parent) : QObject(parent), m_look(look), m_icon(icon(Icon::Image, look.colours().ink)) {}

    QSizeF intrinsicSize(QTextDocument*, int, const QTextFormat&) override { return QSizeF(m_look.px(18), m_look.px(18)); }
    void drawObject(QPainter* painter, const QRectF& area, QTextDocument*, int, const QTextFormat&) override
    {
        m_icon.paint(painter, area.toRect());
    }

private:
    const Look m_look;
    const QIcon m_icon;
};

// Refuses everything the text asks for. An empty answer would make Qt look on disk itself.
class ClosedDocument : public QTextDocument {
    Q_OBJECT
public:
    ClosedDocument() { setUndoRedoEnabled(false); }

    // Only now, with all names of pictures gone, the document gets its layout: before, every step of building it
    // would be laid out, and Qt's own handler would look for the pictures.
    void finish(const Look& look)
    {
        documentLayout()->registerHandler(QTextFormat::ImageObject, new PictureMark(look, this));
    }

protected:
    QVariant loadResource(int type, const QUrl&) override
    {
        if (type != ImageResource)
            return QString(QStringLiteral(" "));
        QImage nothing(1, 1, QImage::Format_ARGB32);
        nothing.fill(Qt::transparent);
        return nothing;
    }
};

// Style sheets mostly set colours and fonts, which are not shown anyway, and make every element slow.
QString withoutStyleSheets(QString html)
{
    for (qsizetype start = 0; (start = html.indexOf(QStringLiteral("<style"), start, Qt::CaseInsensitive)) >= 0;) {
        const qsizetype end = html.indexOf(QStringLiteral("</style"), start, Qt::CaseInsensitive);
        html.remove(start, end < 0 ? html.size() - start : end - start);
        start += end < 0 ? 0 : 1; // the end tag stays and does no harm
    }
    return html;
}

int spanIn(QStringView tag, QStringView attribute)
{
    const qsizetype at = tag.indexOf(attribute, 0, Qt::CaseInsensitive);
    qint64 value = 0;
    if (at >= 0) {
        for (const QChar character : tag.sliced(at + attribute.size()).first(std::min<qsizetype>(tag.size() - at - attribute.size(), 20))) {
            if (character.isDigit())
                value = std::min<qint64>(value * 10 + character.digitValue(), 1'000'000);
            else if (value > 0)
                break;
        }
    }
    return static_cast<int>(std::max<qint64>(value, 1));
}

// Estimates without parsing how long parsing and laying out would take. Deep nesting and large tables are what takes
// Qt seconds or minutes; tags that Qt would not understand are counted as if it did.
bool isTooComplex(const QString& html)
{
    static const QSet<QString> alone{"br", "img", "hr", "input", "meta", "link", "col", "area", "base", "wbr", "embed", "source"};
    static const QSet<QString> endingThemselves{"p", "li", "td", "th", "tr", "dt", "dd", "option", "thead", "tbody", "tfoot", "colgroup"};
    struct Table { qint64 row = 0, columns = 0, height = 1, widest = 1, counted = 0; };
    QStringList open;
    std::vector<Table> tables;
    int tags = 0, items = 0, pictures = 0, tableCount = 0;
    qint64 cells = 0;

    for (qsizetype at = html.indexOf(u'<'); at >= 0; at = html.indexOf(u'<', at + 1)) {
        if (QStringView(html).sliced(at).startsWith(u"<!--")) {
            const qsizetype end = html.indexOf(QStringLiteral("-->"), at + 4);
            if (end < 0)
                break;
            at = end;
            continue;
        }
        const bool isEnd = at + 1 < html.size() && html[at + 1] == u'/';
        qsizetype nameEnd = at + (isEnd ? 2 : 1);
        const qsizetype nameStart = nameEnd;
        while (nameEnd < html.size() && nameEnd - nameStart < 20 && (html[nameEnd].isLetterOrNumber() || html[nameEnd] == u':'))
            ++nameEnd;
        const QString name = html.sliced(nameStart, nameEnd - nameStart).toLower();
        if (name.isEmpty())
            continue;
        if (++tags > maxTags)
            return true;
        const qsizetype tagEnd = html.indexOf(u'>', nameEnd);
        const QStringView tag = QStringView(html).sliced(nameEnd, (tagEnd < 0 ? html.size() : tagEnd) - nameEnd);

        if (isEnd) {
            for (qsizetype i = open.size() - 1; i >= 0; --i) {
                if (open[i] == name) {
                    if (name == u"table")
                        tables.pop_back();
                    open.resize(i);
                    break;
                }
                if (open[i] == u"table")
                    break; // a cell does not end what stands around its table
            }
            continue;
        }
        if ((name == u"li" && ++items > maxListItems) || (name == u"img" && ++pictures > maxPictures))
            return true;
        if (name == u"table") {
            tables.emplace_back();
            if (++tableCount > maxTables || tables.size() > maxTableDepth)
                return true;
        } else if (!tables.empty() && (name == u"tr" || name == u"td" || name == u"th")) {
            Table& table = tables.back();
            if (name == u"tr") {
                ++table.row;
                table.columns = 0;
            } else {
                table.columns += spanIn(tag, u"colspan");
                table.widest = std::max(table.widest, table.columns);
                table.height = std::max(table.height, std::max<qint64>(table.row, 1) + spanIn(tag, u"rowspan") - 1);
            }
            // Every cell is laid out twice, so each level of tables doubles the work of those inside.
            const qint64 now = table.height * table.widest << (tables.size() - 1);
            cells += now - table.counted;
            table.counted = now;
            if (cells > maxCells)
                return true;
        }
        if (!alone.contains(name) && !endingThemselves.contains(name) && !tag.endsWith(u'/')) {
            open << name;
            if (open.size() > maxDepth)
                return true;
        }
    }
    return false;
}

QByteArray formatOf(const Entry& entry, const char* name)
{
    for (const Format& format : entry.formats) {
        if (format.name.split(';').constFirst().trimmed().toLower() == name)
            return format.data;
    }
    return {};
}

// Characters that Qt's documents use for themselves.
QString displayable(QString text)
{
    for (QChar& character : text) {
        if (character.isNull() || character == QChar(0xfdd0) || character == QChar(0xfdd1))
            character = QChar::ReplacementCharacter;
    }
    return text;
}

qint64 charactersIn(const QString& text)
{
    return text.size() - std::ranges::count_if(text, [](QChar unit) { return unit.isLowSurrogate(); });
}

// How much of a text is shown. A character outside the basic plane counts as one and is not cut in half.
qsizetype shownLength(const QString& text)
{
    qsizetype characters = 0, piece = 0, inLongPieces = 0;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar unit = text[i];
        if (unit.isLowSurrogate() && i > 0 && text[i - 1].isHighSurrogate())
            continue;
        if (++characters > shownCharacters)
            return i;
        const char16_t code = unit.unicode();
        const bool canBreak = unit.isSpace() || (code >= 0x2e80 && code < 0xd800) || code >= 0xfdd0; // Chinese, borders of tables
        piece = canBreak ? 0 : piece + 1;
        if (piece >= longPiece)
            inLongPieces += piece == longPiece ? longPiece : 1;
        if (inLongPieces > shownInLongPieces)
            return i;
    }
    return text.size();
}

class Simplifier {
public:
    Simplifier(QTextDocument& document, const Look& look) : m_document(document), m_look(look), m_cursor(&document) {}

    void run()
    {
        m_cursor.beginEditBlock();
        simplify(m_document.rootFrame());
        simplifyBlocks();
        m_cursor.endEditBlock();
    }

    static QTextBlockFormat plainBlock(const Look& look)
    {
        QTextBlockFormat format;
        const int natural = QFontMetrics(look.font(15)).height();
        format.setLineHeight(std::max(100.0, 100.0 * look.px(24) / natural), QTextBlockFormat::ProportionalHeight);
        return format;
    }

private:
    static double relativeSize(const QTextCharFormat& format)
    {
        double size = 1;
        if (format.hasProperty(QTextFormat::FontPixelSize)) {
            size = format.intProperty(QTextFormat::FontPixelSize) / 16.0;
        } else if (format.hasProperty(QTextFormat::FontPointSize)) {
            size = format.doubleProperty(QTextFormat::FontPointSize) / 12.0;
        } else if (format.hasProperty(QTextFormat::FontSizeAdjustment)) {
            static constexpr double steps[] = {0.7, 0.8, 1.0, 1.2, 1.5, 2.0, 2.4}; // as Qt draws them
            size = steps[std::clamp(format.intProperty(QTextFormat::FontSizeAdjustment) + 2, 0, 6)];
        }
        return std::clamp(size, 0.8, 2.0);
    }

    QTextCharFormat simplified(const QTextCharFormat& old) const
    {
        if (old.isImageFormat())
            return QTextImageFormat();
        QTextCharFormat format;
        if (old.fontWeight() >= QFont::DemiBold)
            format.setFontWeight(QFont::Bold);
        if (old.fontItalic())
            format.setFontItalic(true);
        if (old.fontUnderline() || old.isAnchor())
            format.setFontUnderline(true);
        if (old.fontStrikeOut())
            format.setFontStrikeOut(true);
        if (old.verticalAlignment() == QTextCharFormat::AlignSubScript || old.verticalAlignment() == QTextCharFormat::AlignSuperScript)
            format.setVerticalAlignment(old.verticalAlignment());
        if (old.fontFixedPitch()) {
            format.setFontFamilies({QFontDatabase::systemFont(QFontDatabase::FixedFont).family()});
            format.setFontFixedPitch(true);
        }
        if (const double size = relativeSize(old); size < 0.99 || size > 1.01)
            format.setProperty(QTextFormat::FontPixelSize, m_look.px(15 * size));
        return format;
    }

    void simplify(QTextFrame* frame)
    {
        if (auto* table = qobject_cast<QTextTable*>(frame)) {
            simplify(*table);
        } else {
            QTextFrameFormat format;
            if (frame == m_document.rootFrame())
                format.setMargin(m_look.px(16));
            frame->setFrameFormat(format);
        }
        for (QTextFrame* child : frame->childFrames())
            simplify(child);
    }

    void simplify(QTextTable& table)
    {
        const QTextTableFormat old = table.format();
        std::vector<QTextTableCell> cells;
        for (int row = 0; row < table.rows(); ++row) {
            for (int column = 0; column < table.columns(); ++column) {
                const QTextTableCell cell = table.cellAt(row, column);
                if (cell.row() == row && cell.column() == column) // else part of a wider or higher one
                    cells.push_back(cell);
            }
        }
        const bool hasLines = old.border() > 0 || std::ranges::any_of(cells, [](const QTextTableCell& cell) {
            const QTextTableCellFormat before = cell.format().toTableCellFormat();
            return before.topBorder() > 0 || before.bottomBorder() > 0 || before.leftBorder() > 0;
        });
        for (QTextTableCell& cell : cells) {
            QTextTableCellFormat format;
            format.setTableCellRowSpan(cell.rowSpan());
            format.setTableCellColumnSpan(cell.columnSpan());
            if (hasLines) { // joined borders are those of the cells
                format.setBorder(1);
                format.setBorderStyle(QTextFrameFormat::BorderStyle_Solid);
                format.setBorderBrush(m_look.colours().mute);
            }
            cell.setFormat(format);
        }
        QTextTableFormat format;
        format.setColumns(old.columns());
        format.setHeaderRowCount(old.headerRowCount());
        format.setCellSpacing(0);
        format.setCellPadding(hasLines ? m_look.px(6) : m_look.px(2));
        format.setBorder(hasLines ? 1 : 0);
        format.setBorderStyle(QTextFrameFormat::BorderStyle_Solid);
        format.setBorderBrush(m_look.colours().mute);
        format.setBorderCollapse(true);
        if (old.width().type() == QTextLength::PercentageLength)
            format.setWidth(QTextLength(QTextLength::PercentageLength, std::clamp(old.width().rawValue(), 1.0, 100.0)));
        format.setTopMargin(m_look.px(4));
        format.setBottomMargin(m_look.px(4));
        table.setFormat(format);
    }

    void simplifyBlocks()
    {
        struct Piece { int start, length; QTextCharFormat format; };
        std::vector<Piece> pieces;
        const QTextBlockFormat plain = plainBlock(m_look);
        for (QTextBlock block = m_document.begin(); block.isValid(); block = block.next()) {
            for (auto part = block.begin(); !part.atEnd(); ++part) {
                const QTextFragment fragment = part.fragment();
                pieces.push_back({fragment.position(), fragment.length(), simplified(fragment.charFormat())});
            }
            const QTextBlockFormat old = block.blockFormat();
            QTextBlockFormat format;
            format.setObjectIndex(old.objectIndex()); // the list it belongs to
            format.setAlignment(old.alignment());
            format.setLayoutDirection(old.layoutDirection());
            format.setHeadingLevel(old.headingLevel());
            format.setIndent(std::clamp(old.indent(), 0, 8));
            format.setLeftMargin(std::clamp(old.leftMargin(), 0.0, static_cast<double>(m_look.px(40))));
            format.setTopMargin(std::clamp(old.topMargin(), 0.0, static_cast<double>(m_look.px(12))));
            format.setBottomMargin(std::clamp(old.bottomMargin(), 0.0, static_cast<double>(m_look.px(12))));
            if (old.hasProperty(QTextFormat::BlockTrailingHorizontalRulerWidth))
                format.setProperty(QTextFormat::BlockTrailingHorizontalRulerWidth, QTextLength(QTextLength::PercentageLength, 100));
            format.setLineHeight(plain.lineHeight(), plain.lineHeightType());
            const QTextCharFormat blockFormat = simplified(block.charFormat());
            if (QTextList* list = block.textList(); list && block == list->item(0)) {
                QTextListFormat listFormat;
                listFormat.setStyle(list->format().style());
                listFormat.setIndent(std::clamp(list->format().indent(), 1, 8));
                listFormat.setStart(list->format().start());
                list->setFormat(listFormat);
            }
            m_cursor.setPosition(block.position());
            m_cursor.setBlockFormat(format);
            // The mark in front of the first paragraph of a cell carries the format of the cell itself.
            const QTextTable* table = m_cursor.currentTable();
            if (!table || table->cellAt(m_cursor).firstCursorPosition() != m_cursor)
                m_cursor.setBlockCharFormat(blockFormat);
        }
        for (const Piece& piece : pieces) {
            m_cursor.setPosition(piece.start);
            m_cursor.setPosition(piece.start + piece.length, QTextCursor::KeepAnchor);
            m_cursor.setCharFormat(piece.format);
        }
    }

    QTextDocument& m_document;
    const Look& m_look;
    QTextCursor m_cursor;
};

// Removes everything behind the given position. A selection that begins inside a table would take the whole
// table, so the table loses its later rows first.
void cutAt(QTextDocument& document, int position)
{
    QTextCursor cursor(&document);
    cursor.beginEditBlock();
    cursor.setPosition(position);
    QTextTable* table = cursor.currentTable();
    while (table && qobject_cast<QTextTable*>(table->parentFrame()))
        table = qobject_cast<QTextTable*>(table->parentFrame());
    int rest = position;
    if (table) {
        const int row = table->cellAt(position).row();
        if (row + 1 < table->rows())
            table->removeRows(row + 1, table->rows() - row - 1);
        rest = table->lastPosition() + 1;
    }
    cursor.setPosition(rest);
    cursor.movePosition(QTextCursor::End, QTextCursor::KeepAnchor);
    cursor.removeSelectedText();
    cursor.endEditBlock();
}

} // namespace

QString plainTextOf(const Entry& entry)
{
    const QByteArray data = formatOf(entry, "text/plain");
    return data.isNull() ? QString() : QString::fromUtf8(data);
}

Preview previewOf(const Entry& entry, const Look& look)
{
    Preview preview;
    const QString plain = plainTextOf(entry);
    preview.characters = charactersIn(plain);

    if (const QByteArray data = formatOf(entry, "text/html"); !data.isEmpty()) {
        QString html;
        if (data.size() <= maxFormattingBytes) {
            QStringDecoder decoder = QStringDecoder::decoderForHtml(data);
            html = withoutStyleSheets(displayable(decoder.isValid() ? QString(decoder(data)) : QString::fromUtf8(data)));
        }
        if (html.isEmpty() || isTooComplex(html)) {
            preview.isTooComplex = true;
        } else {
            auto document = std::make_unique<ClosedDocument>();
            document->setDefaultFont(look.font(15));
            document->setHtml(html);
            if (plain.isNull())
                preview.characters = charactersIn(document->toPlainText());
            const QString shown = document->toRawText();
            if (const qsizetype end = shownLength(shown); end < shown.size()) {
                cutAt(*document, static_cast<int>(end));
                preview.isCut = true;
            }
            Simplifier(*document, look).run();
            document->finish(look);
            preview.document = std::move(document);
            preview.isFormatted = true;
            return preview;
        }
    }
    if (plain.isNull())
        return preview;

    const qsizetype end = shownLength(plain);
    preview.isCut = end < plain.size();
    auto document = std::make_unique<ClosedDocument>();
    document->setDefaultFont(look.font(15));
    document->setDocumentMargin(look.px(16));
    QTextCursor cursor(document.get());
    cursor.setBlockFormat(Simplifier::plainBlock(look));
    cursor.insertText(displayable(plain.left(end)));
    document->finish(look);
    preview.document = std::move(document);
    return preview;
}

PreviewView::PreviewView(QWidget* parent) : QTextEdit(parent)
{
    setReadOnly(true);
    setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    setFrameShape(QFrame::NoFrame);
    setContextMenuPolicy(Qt::NoContextMenu);
    setTabChangesFocus(true);
}

QMimeData* PreviewView::createMimeDataFromSelection() const
{
    auto* data = new QMimeData;
    data->setText(textCursor().selectedText().replace(QChar::ParagraphSeparator, u'\n').replace(QChar::LineSeparator, u'\n'));
    return data;
}

} // namespace clip::app

#include "preview_document.moc"
