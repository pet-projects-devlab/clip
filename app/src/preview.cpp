#include "preview.hpp"
#include "clip/text_match.hpp"
#include "clipboard.hpp"
#include "entry_list.hpp"

#include <QApplication>
#include <QBoxLayout>
#include <QGridLayout>
#include <QScrollBar>

namespace clip::app {

namespace {

constexpr int shownFiles = 200;
constexpr int isAdded = QTextFormat::UserProperty; // text that does not come from the entry

QString shortened(const QString& text, qsizetype limit)
{
    return text.size() > limit ? text.left(limit) + u'…' : text;
}

struct Place {
    QString name;
    QString folder;
};

// Splits before decoding, because a name may hold an encoded slash.
Place placeOf(QByteArray uri)
{
    if (uri.startsWith("file:///"))
        uri.remove(0, 7);
    while (uri.size() > 1 && uri.endsWith('/'))
        uri.chop(1);
    const auto readable = [](const QByteArray& part, qsizetype limit) {
        QString text = QString::fromUtf8(QByteArray::fromPercentEncoding(part));
        for (QChar& character : text) {
            if (character.category() == QChar::Other_Control)
                character = QChar::ReplacementCharacter;
        }
        return shortened(text, limit);
    };
    const qsizetype slash = uri.lastIndexOf('/');
    if (slash < 0 || slash + 1 == uri.size())
        return {readable(uri, 255), {}};
    return {readable(uri.sliced(slash + 1), 255), readable(uri.first(std::max<qsizetype>(slash, 1)), 1'000)};
}

QString kindOf(const EntrySummary& entry, const Wording& wording)
{
    switch (entry.type) {
    case EntryType::Link: return wording(text::kindLink);
    case EntryType::Image: return wording(text::kindPicture);
    case EntryType::Files: return wording(entry.fileCount == 1 ? text::kindFile : text::kindFiles);
    case EntryType::Text: break;
    }
    return wording(entry.formatted ? text::kindFormatted : text::kindText);
}

QStringList originOf(const EntrySummary& entry, const Wording& wording, QDate today)
{
    return {wording.moment(QDateTime::fromMSecsSinceEpoch(entry.lastCopiedMs), today), shortened(programName(entry, wording), 100)};
}

std::unique_ptr<QTextDocument> emptyDocument(const Look& look)
{
    auto document = std::make_unique<QTextDocument>();
    document->setUndoRedoEnabled(false);
    document->setDefaultFont(look.font(15));
    document->setDocumentMargin(look.px(16));
    return document;
}

std::unique_ptr<QTextDocument> fileDetails(const QList<FileDetails>& files, const Wording& wording, const Look& look)
{
    auto document = emptyDocument(look);
    QTextCursor cursor(document.get());
    QTextCharFormat plain;
    QTextCharFormat second;
    second.setForeground(look.colours().mute);
    second.setProperty(QTextFormat::FontPixelSize, look.px(13));
    QTextCharFormat added = second;
    added.setProperty(isAdded, true);
    QTextBlockFormat first;
    QTextBlockFormat later;
    later.setTopMargin(look.px(8));
    const auto shown = std::min<qsizetype>(files.size(), shownFiles);
    for (qsizetype i = 0; i < shown; ++i) {
        const Place place = placeOf(files[i].uri);
        if (i > 0)
            cursor.insertBlock(later, plain);
        cursor.insertText(place.name, plain);
        cursor.insertBlock(first, second);
        cursor.insertText(place.folder, second);
        if (files[i].size && !files[i].isFolder.value_or(false))
            cursor.insertText((place.folder.isEmpty() ? QString() : QStringLiteral(" · ")) + wording.size(*files[i].size), added);
    }
    if (files.size() > shown) {
        cursor.insertBlock(later, plain);
        plain.setProperty(isAdded, true);
        cursor.insertText(wording(text::andMore, wording.number(files.size() - shown)), plain);
    }
    return document;
}

} // namespace

PreviewPane::PreviewPane(const Wording& wording, QWidget* parent)
    : Area(&Colours::win, parent), m_wording(wording), m_look(false, QApplication::font()),
      m_title(new Label(QStringLiteral("previewTitle"), 16, &Colours::ink, QFont::DemiBold)),
      m_details(new Label(QStringLiteral("previewDetails"), 13, &Colours::mute)),
      m_pin(new Button(Button::Kind::IconOnly, QStringLiteral("pin"))),
      m_delete(new Button(Button::Kind::IconOnly, QStringLiteral("delete"))), m_frame(new FieldFrame), m_text(new PreviewView),
      m_picture(new PictureView(wording)), m_pictureDetails(buildPictureDetails()),
      m_note(new Label(QStringLiteral("previewNote"), 13, &Colours::mute)),
      m_copy(new Button(Button::Kind::Main, QStringLiteral("copy"))), m_copyPlain(new Button(Button::Kind::Normal, QStringLiteral("copyPlain"))),
      m_save(new Button(Button::Kind::Normal, QStringLiteral("savePicture")))
{
    auto* rows = new QVBoxLayout(this);
    rows->setContentsMargins(m_look.px(20), m_look.px(16), m_look.px(20), m_look.px(16));
    rows->setSpacing(m_look.px(12));
    rows->addStrut(m_look.px(260)); // at least; the buttons may need more

    // A long name must not make the pane wider.
    for (Label* label : {m_title, m_details, m_note}) {
        label->setWordWrap(true);
        QSizePolicy policy = label->sizePolicy();
        policy.setHorizontalPolicy(QSizePolicy::Ignored);
        label->setSizePolicy(policy);
    }
    auto* heading = new QVBoxLayout;
    heading->setSpacing(m_look.px(4));
    heading->addWidget(m_title);
    heading->addWidget(m_details);
    m_pin->setSymbol(Icon::Pin);
    m_pin->setCheckable(true);
    m_delete->setSymbol(Icon::Trash);
    m_delete->setToolTip(m_wording(text::remove) + QStringLiteral(" (Del)"));
    m_delete->setAccessibleName(m_wording(text::remove));
    connect(m_pin, &Button::clicked, this, [this] {
        m_pin->setChecked(!m_pin->isChecked()); // whoever pins says how it is
        emit pinWanted();
    });
    connect(m_delete, &Button::clicked, this, &PreviewPane::deleteWanted);
    auto* top = new QHBoxLayout;
    top->setSpacing(m_look.px(4));
    top->addLayout(heading, 1);
    top->addWidget(m_pin, 0, Qt::AlignTop);
    top->addWidget(m_delete, 0, Qt::AlignTop);
    rows->addLayout(top);
    setPinned(false);

    m_text->setObjectName(QStringLiteral("previewText"));
    m_text->setAccessibleName(m_wording(text::kindText));
    auto* inside = new QVBoxLayout(m_frame);
    inside->setContentsMargins(3, 3, 3, 3); // for the frame and its focus ring
    inside->addWidget(m_text);
    m_frame->setField(m_text);
    rows->addWidget(m_frame, 1);
    rows->addWidget(m_picture, 1);
    rows->addWidget(m_pictureDetails);
    m_picture->hide();
    m_pictureDetails->hide();
    rows->addWidget(m_note);
    rows->addStretch(0);

    m_copy->setLabel(m_wording(text::copy));
    m_copy->setKey(QStringLiteral("Enter"));
    m_copyPlain->setLabel(m_wording(text::withoutFormatting));
    m_copyPlain->setKey(QStringLiteral("Shift+Enter"));
    m_copyPlain->hide();
    connect(m_copy, &Button::clicked, this, [this] { emit copyWanted(false); });
    connect(m_copyPlain, &Button::clicked, this, [this] { emit copyWanted(true); });
    m_save->setLabel(m_wording(text::saveAs));
    m_save->setSymbol(Icon::Save);
    m_save->hide();
    connect(m_save, &Button::clicked, this, &PreviewPane::saveWanted);
    auto* buttons = new QHBoxLayout;
    buttons->setSpacing(m_look.px(10));
    buttons->addWidget(m_copy);
    buttons->addWidget(m_copyPlain);
    buttons->addWidget(m_save);
    buttons->addStretch();
    rows->addLayout(buttons);
    m_note->hide();
}

QWidget* PreviewPane::buildPictureDetails()
{
    auto* details = new QWidget;
    auto* columns = new QGridLayout(details);
    columns->setContentsMargins(0, 0, 0, 0);
    columns->setHorizontalSpacing(m_look.px(12));
    columns->setVerticalSpacing(m_look.px(2));
    int column = 0;
    const auto add = [&](const Text& meaning, const char* name) {
        auto* label = new Label({}, 13, &Colours::mute);
        label->setText(m_wording(meaning));
        auto* value = new Label(QString::fromLatin1(name), 14, &Colours::ink);
        value->setWordWrap(true);
        QSizePolicy policy = value->sizePolicy();
        policy.setHorizontalPolicy(QSizePolicy::Ignored);
        value->setSizePolicy(policy);
        columns->addWidget(label, 0, column);
        columns->addWidget(value, 1, column, Qt::AlignTop);
        columns->setColumnStretch(column++, 1);
        return value;
    };
    m_dimensions = add(text::labelDimensions, "pictureDimensions");
    m_format = add(text::labelFormat, "pictureFormat");
    m_data = add(text::labelData, "pictureData");
    m_program = add(text::labelProgram, "pictureProgram");
    return details;
}

void PreviewPane::showPictureDetails(const EntrySummary& entry)
{
    const QString unknown = QStringLiteral("—");
    m_dimensions->setText(entry.imageSize ? QStringLiteral("%1 × %2").arg(entry.imageSize->width()).arg(entry.imageSize->height()) : unknown);
    const QString format = shortened(pictureFormat(entry), 20);
    m_format->setText(format.isEmpty() ? unknown : format);
    m_data->setText(m_wording.size(entry.size));
    m_program->setText(shortened(programName(entry, m_wording), 100));
}

void PreviewPane::setPicture(const QImage& picture)
{
    m_picture->setPicture(picture);
}

void PreviewPane::dropPicture()
{
    m_picture->clear();
}

void PreviewPane::setLook(const Look& look)
{
    Area::setLook(look);
    m_look = look;
}

void PreviewPane::setDocument(std::unique_ptr<QTextDocument> document)
{
    m_text->setExtraSelections({});
    m_frame->setVisible(document != nullptr);
    if (!document)
        document = emptyDocument(m_look);
    m_text->setDocument(document.get());
    m_document = std::move(document); // the view needs the old one until here
}

void PreviewPane::show(const Entry& entry, const QString& words, QDate today, bool expectPicture)
{
    const EntrySummary& summary = entry.summary;
    const bool isPicture = summary.type == EntryType::Image;
    if (!isPicture)
        m_picture->clear();
    else if (expectPicture)
        m_picture->expect();
    m_picture->setVisible(isPicture);
    m_pictureDetails->setVisible(isPicture);
    m_save->setVisible(isPicture);
    QStringList details = originOf(summary, m_wording, today);
    QStringList notes;
    if (isPicture) {
        details.removeLast(); // the program stands below the picture
        setDocument(nullptr);
        showPictureDetails(summary);
    } else if (summary.type == EntryType::Files) {
        setDocument(fileDetails(entry.files, m_wording, m_look));
        mark(words);
    } else {
        Preview preview = previewOf(entry, m_look);
        if (preview.document)
            details << m_wording.count(text::characters, preview.characters);
        else if (!preview.isTooComplex)
            notes << m_wording(text::cannotShow);
        if (preview.isTooComplex)
            notes << m_wording(preview.document ? text::tooComplex : text::cannotShow);
        if (preview.isCut)
            notes << m_wording(text::onlyBeginning);
        setDocument(std::move(preview.document));
        mark(words);
    }
    if (summary.searchableInPart)
        notes << m_wording(text::searchableInPart);
    showHeading(summary, details);
    m_note->setText(notes.join(u'\n'));
    m_note->setVisible(!notes.isEmpty());
    m_copyPlain->setVisible(hasFormattingToLeaveOut(entry));
}

void PreviewPane::showHeading(const EntrySummary& entry, const QStringList& details)
{
    setPinned(entry.pinned);
    m_title->setText(kindOf(entry, m_wording));
    m_details->setText(details.join(QStringLiteral(" · ")));
}

void PreviewPane::showUnread(const EntrySummary& entry, QDate today)
{
    setDocument(nullptr);
    m_picture->clear();
    for (QWidget* widget : std::initializer_list<QWidget*>{m_picture, m_pictureDetails, m_save})
        widget->hide();
    showHeading(entry, originOf(entry, m_wording, today));
    m_note->hide();
    m_copyPlain->hide();
}

void PreviewPane::clear()
{
    setDocument(nullptr);
    m_picture->clear();
    for (QWidget* widget : std::initializer_list<QWidget*>{m_picture, m_pictureDetails, m_save})
        widget->hide();
    m_title->clear();
    m_details->clear();
    m_note->hide();
}

void PreviewPane::setPinned(bool pinned)
{
    const QString meaning = m_wording(pinned ? text::unpin : text::pin);
    m_pin->setChecked(pinned);
    m_pin->setToolTip(meaning + QStringLiteral(" (Ctrl+P)"));
    m_pin->setAccessibleName(meaning);
}

bool PreviewPane::copySelection()
{
    if (!m_text->textCursor().hasSelection())
        return false;
    m_text->copy();
    return true;
}

void PreviewPane::mark(const QString& words)
{
    QList<QTextEdit::ExtraSelection> marks;
    // The raw text has the same positions as the document.
    for (const Match& match : matches(m_document->toRawText(), words)) {
        QTextEdit::ExtraSelection mark;
        mark.cursor = QTextCursor(m_document.get());
        mark.cursor.setPosition(static_cast<int>(match.start));
        mark.cursor.setPosition(static_cast<int>(match.start + match.length), QTextCursor::KeepAnchor);
        if (mark.cursor.charFormat().boolProperty(isAdded))
            continue;
        mark.format.setBackground(m_look.colours().mark);
        marks << mark;
    }
    m_text->setExtraSelections(marks);
    if (marks.isEmpty())
        return;
    QTextCursor first(m_document.get());
    first.setPosition(marks.first().cursor.selectionStart());
    m_text->setTextCursor(first);
    m_text->ensureCursorVisible();
    // Not at the very edge, so that one sees what is around it.
    const QRect place = m_text->cursorRect();
    if (m_text->verticalScrollBar()->value() > 0)
        m_text->verticalScrollBar()->setValue(m_text->verticalScrollBar()->value() + place.center().y() - m_text->viewport()->height() / 2);
}

} // namespace clip::app
