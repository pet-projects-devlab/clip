#include "preview_document.hpp"
#include "icons.hpp"

#include <QAbstractTextDocumentLayout>
#include <QFontDatabase>
#include <QMimeData>
#include <QPainter>
#include <QStringDecoder>
#include <QTextBlock>
#include <QTextList>
#include <QTextTable>

#include <algorithm>

namespace clip::app {

namespace {

constexpr qsizetype shownCharacters = 100'000;
constexpr qsizetype maxFormattingBytes = 300'000;
constexpr int maxTables = 500;
constexpr int maxTableDepth = 8;

// Stands for every picture. Qt's own handler looks for the named file on disk, even if the document has refused it.
class PictureMark : public QObject, public QTextObjectInterface {
    Q_OBJECT
    Q_INTERFACES(QTextObjectInterface)
public:
    PictureMark(const Look& look, QObject* parent) : QObject(parent), m_look(look) {}

    QSizeF intrinsicSize(QTextDocument*, int, const QTextFormat&) override { return QSizeF(m_look.px(18), m_look.px(18)); }
    void drawObject(QPainter* painter, const QRectF& area, QTextDocument*, int, const QTextFormat&) override
    {
        icon(Icon::Image, m_look.colours().ink).paint(painter, area.toRect());
    }

private:
    const Look m_look;
};

// Refuses everything the text asks for. An empty answer would make Qt look on disk itself.
class ClosedDocument : public QTextDocument {
    Q_OBJECT
public:
    explicit ClosedDocument(const Look& look)
    {
        setUndoRedoEnabled(false);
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

// Counts tables without parsing, because parsing deep ones is what takes long.
bool hasTooManyTables(const QString& html)
{
    int tables = 0, depth = 0;
    for (qsizetype at = html.indexOf(u'<'); at >= 0; at = html.indexOf(u'<', at + 1)) {
        QStringView tag = QStringView(html).mid(at + 1, 7);
        const bool isEnd = tag.startsWith(u'/');
        tag = tag.mid(isEnd ? 1 : 0, 6);
        if (!tag.startsWith(u"table", Qt::CaseInsensitive) || (tag.size() == 6 && tag[5].isLetterOrNumber()))
            continue;
        depth = isEnd ? std::max(depth - 1, 0) : depth + 1;
        tables += isEnd ? 0 : 1;
        if (tables > maxTables || depth > maxTableDepth)
            return true;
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
        bool hasLines = old.border() > 0;
        for (int row = 0; row < table.rows(); ++row) {
            for (int column = 0; column < table.columns(); ++column) {
                QTextTableCell cell = table.cellAt(row, column);
                if (cell.row() != row || cell.column() != column)
                    continue; // part of a wider or higher one
                const QTextTableCellFormat before = cell.format().toTableCellFormat();
                hasLines = hasLines || before.topBorder() > 0 || before.bottomBorder() > 0 || before.leftBorder() > 0;
                QTextTableCellFormat format;
                format.setTableCellRowSpan(before.tableCellRowSpan());
                format.setTableCellColumnSpan(before.tableCellColumnSpan());
                cell.setFormat(format);
            }
        }
        QTextTableFormat format;
        format.setColumns(old.columns());
        format.setHeaderRowCount(old.headerRowCount());
        format.setCellSpacing(0);
        format.setCellPadding(hasLines ? m_look.px(6) : m_look.px(2));
        format.setBorder(hasLines ? 1 : 0);
        format.setBorderStyle(QTextFrameFormat::BorderStyle_Solid);
        format.setBorderBrush(m_look.colours().line);
        format.setBorderCollapse(true);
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
            html = displayable(decoder.isValid() ? QString(decoder(data)) : QString::fromUtf8(data));
        }
        if (html.isEmpty() || hasTooManyTables(html)) {
            preview.isTooComplex = true;
        } else {
            preview.document = std::make_unique<ClosedDocument>(look);
            preview.document->setDefaultFont(look.font(15));
            preview.document->setHtml(html);
            if (plain.isNull())
                preview.characters = charactersIn(preview.document->toPlainText());
            if (preview.document->characterCount() - 1 > shownCharacters) {
                cutAt(*preview.document, shownCharacters);
                preview.isCut = true;
            }
            Simplifier(*preview.document, look).run();
            preview.isFormatted = true;
            return preview;
        }
    }
    if (plain.isNull())
        return preview;

    // The first characters; one outside the basic plane counts as one and is not cut in half.
    qsizetype end = std::min(plain.size(), shownCharacters);
    if (preview.characters > shownCharacters) {
        preview.isCut = true;
        for (qsizetype more = std::ranges::count_if(QStringView(plain).first(end), [](QChar unit) { return unit.isLowSurrogate(); }); more > 0;) {
            const QStringView next = QStringView(plain).mid(end, more);
            end += next.size();
            more = std::ranges::count_if(next, [](QChar unit) { return unit.isLowSurrogate(); });
        }
        if (end < plain.size() && plain[end].isLowSurrogate())
            ++end;
    } else {
        end = plain.size();
    }
    preview.document = std::make_unique<ClosedDocument>(look);
    preview.document->setDefaultFont(look.font(15));
    preview.document->setDocumentMargin(look.px(16));
    QTextCursor cursor(preview.document.get());
    cursor.setBlockFormat(Simplifier::plainBlock(look));
    cursor.insertText(displayable(plain.left(end)));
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
