#include "preview.hpp"
#include "clip/text_match.hpp"
#include "clipboard.hpp"
#include "entry_list.hpp"
#include "flow_layout.hpp"

#include <QApplication>
#include <QBoxLayout>
#include <QGridLayout>
#include <QScrollBar>

namespace clip::app {

namespace {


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

} // namespace

PreviewPane::PreviewPane(const Wording& wording, ProgramIcons& icons, QWidget* parent)
    : Area(&Colours::win, parent), m_wording(wording), m_look(false, QApplication::font()),
      m_programIcon(new ProgramSymbol(QStringLiteral("programIcon"), icons, 28)),
      m_pictureProgramIcon(new ProgramSymbol(QStringLiteral("pictureProgramIcon"), icons, 16)), m_heading(new QWidget),
      m_title(new Label(QStringLiteral("previewTitle"), 16, &Colours::ink, QFont::DemiBold)),
      m_details(new Label(QStringLiteral("previewDetails"), 13, &Colours::mute)),
      m_pin(new Button(Button::Kind::IconOnly, QStringLiteral("pin"))),
      m_delete(new Button(Button::Kind::IconOnly, QStringLiteral("delete"))), m_frame(new FieldFrame), m_text(new PreviewView),
      m_picture(new PictureView(wording)), m_pictureDetails(buildPictureDetails()),
      m_fileHeading(new FileHeading(wording, icons)), m_files(new FileView(wording, icons)),
      m_note(new Label(QStringLiteral("previewNote"), 13, &Colours::mute)),
      m_copy(new Button(Button::Kind::Main, QStringLiteral("copy"))), m_copyPlain(new Button(Button::Kind::Normal, QStringLiteral("copyPlain"))),
      m_save(new Button(Button::Kind::Normal, QStringLiteral("savePicture"))),
      m_copyPath(new Button(Button::Kind::Normal, QStringLiteral("copyPath"))),
      m_open(new Button(Button::Kind::Normal, QStringLiteral("openFile"))),
      m_showInFolder(new Button(Button::Kind::Normal, QStringLiteral("showFile")))
{
    auto* rows = new QVBoxLayout(this);
    setMeasures(rows, {20, 16, 20, 16}, 12);
    setLeastSize(this, 404, 0); // the four buttons for files need two rows then

    // A long name must not make the pane wider.
    for (Label* label : {m_title, m_details, m_note}) {
        label->setWordWrap(true);
        QSizePolicy policy = label->sizePolicy();
        policy.setHorizontalPolicy(QSizePolicy::Ignored);
        label->setSizePolicy(policy);
    }
    auto* heading = new QVBoxLayout(m_heading);
    setMeasures(heading, {}, 4);
    heading->addWidget(m_title);
    heading->addWidget(m_details);
    m_pin->setSymbol(Icon::Pin);
    m_pin->setCheckable(true);
    m_delete->setSymbol(Icon::Trash);
    connect(m_pin, &Button::clicked, this, [this] {
        m_pin->setChecked(!m_pin->isChecked()); // whoever pins says how it is
        emit pinWanted();
    });
    connect(m_delete, &Button::clicked, this, &PreviewPane::deleteWanted);
    auto* top = new QHBoxLayout;
    setMeasures(top, {}, 4);
    top->addWidget(m_programIcon, 0, Qt::AlignTop);
    top->addWidget(new Gap(0)); // so the spacing comes twice
    top->addWidget(m_heading, 1);
    top->addWidget(m_fileHeading, 1);
    top->addWidget(m_pin, 0, Qt::AlignTop);
    top->addWidget(m_delete, 0, Qt::AlignTop);
    rows->addLayout(top);
    m_text->setObjectName(QStringLiteral("previewText"));
    auto* inside = new QVBoxLayout(m_frame);
    inside->setContentsMargins(3, 3, 3, 3); // for the frame and its focus ring
    inside->addWidget(m_text);
    m_frame->setField(m_text);
    rows->addWidget(m_frame, 1);
    rows->addWidget(m_picture, 1);
    rows->addWidget(m_pictureDetails);
    rows->addWidget(m_files, 1);
    rows->addWidget(m_note);
    rows->addStretch(0);

    setKeys(QStringLiteral("Enter"), QStringLiteral("Shift+Enter"));
    m_copyPlain->hide();
    connect(m_copy, &Button::clicked, this, [this] { emit copyWanted(false); });
    connect(m_copyPlain, &Button::clicked, this, [this] { emit copyWanted(true); });
    m_save->setSymbol(Icon::Save);
    connect(m_save, &Button::clicked, this, &PreviewPane::saveWanted);
    m_copyPath->setSymbol(Icon::Copy);
    m_open->setSymbol(Icon::Open);
    m_showInFolder->setSymbol(Icon::ShowInFolder);
    connect(m_copyPath, &Button::clicked, this, &PreviewPane::copyPathWanted);
    connect(m_open, &Button::clicked, this, &PreviewPane::openWanted);
    connect(m_showInFolder, &Button::clicked, this, &PreviewPane::showInFolderWanted);
    auto* buttons = new FlowLayout(0);
    setMeasures(buttons, {}, 10);
    for (Button* button : {m_copy, m_copyPlain, m_save, m_copyPath, m_open, m_showInFolder})
        buttons->addWidget(button);
    rows->addLayout(buttons);
    m_note->hide();
    hideOthers(EntryType::Text);
    m_wording.keep(this, [this] {
        m_delete->setToolTip(m_wording(text::remove) + QStringLiteral(" (Del)"));
        m_delete->setAccessibleName(m_wording(text::remove));
        m_text->setAccessibleName(m_wording(text::kindText));
        m_copy->setLabel(m_wording(text::copy));
        m_copyPlain->setLabel(m_wording(text::withoutFormatting));
        m_save->setLabel(m_wording(text::saveAs));
        m_open->setLabel(m_wording(text::open));
        m_showInFolder->setLabel(m_wording(text::showInFolder));
        setPinned(m_pin->isChecked());
    });
}

QWidget* PreviewPane::buildPictureDetails()
{
    auto* details = new QWidget;
    auto* columns = new QGridLayout(details);
    setMeasures(columns, {}, 12, 2);
    int column = 0;
    const auto add = [&](const Text& meaning, const char* name) {
        auto* label = new Label({}, 13, &Colours::mute);
        m_wording.keep(label, [this, label, &meaning] { label->setText(m_wording(meaning)); });
        auto* value = new Label(QString::fromLatin1(name), 14, &Colours::ink);
        value->setOneLine();
        columns->addWidget(label, 0, column);
        columns->addWidget(value, 1, column);
        columns->setColumnStretch(column++, 1);
        return value;
    };
    m_dimensions = add(text::labelDimensions, "pictureDimensions");
    m_format = add(text::labelFormat, "pictureFormat");
    m_data = add(text::labelData, "pictureData");
    m_program = add(text::labelProgram, "pictureProgram");
    auto* program = new QHBoxLayout;
    setMeasures(program, {}, 6);
    columns->removeWidget(m_program);
    program->addWidget(m_pictureProgramIcon);
    program->addWidget(m_program, 1);
    columns->addLayout(program, 1, column - 1);
    return details;
}

void PreviewPane::showProgram(ProgramSymbol* symbol, const EntrySummary& entry)
{
    symbol->show(entry.program, m_wording(text::activeWhenCopied, shortened(programName(entry, m_wording), 100)));
}

void PreviewPane::showPictureDetails(const EntrySummary& entry)
{
    const QString unknown = QStringLiteral("—");
    m_dimensions->setText(entry.imageSize ? QStringLiteral("%1 × %2").arg(entry.imageSize->width()).arg(entry.imageSize->height()) : unknown);
    const QString format = shortened(pictureFormat(entry), 20);
    m_format->setText(format.isEmpty() ? unknown : format);
    m_data->setText(m_wording.size(entry.size));
    m_program->setText(shortened(programName(entry, m_wording), 100));
    showProgram(m_pictureProgramIcon, entry);
}

void PreviewPane::setPicture(const QImage& picture)
{
    m_picture->setPicture(picture);
}

void PreviewPane::dropPicture()
{
    m_picture->clear();
}

void PreviewPane::setFilesNow(const QList<FileNow>& now)
{
    m_fileHeading->setNow(now);
    m_files->setNow(now);
}

std::optional<FileDetails> PreviewPane::chosenFile() const
{
    return m_files->isHidden() ? std::nullopt : m_files->chosen();
}

void PreviewPane::focusFiles()
{
    findChild<FileList*>()->setFocus();
}

bool PreviewPane::offersPlain() const { return !m_copyPlain->isHidden(); }

void PreviewPane::setWaiting(bool waiting)
{
    m_open->setWaiting(waiting);
    m_showInFolder->setWaiting(waiting);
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
    hideOthers(summary.type);
    QStringList details = originOf(summary, m_wording, today);
    QStringList notes;
    if (summary.type == EntryType::Image) {
        if (expectPicture)
            m_picture->expect();
        for (QWidget* widget : std::initializer_list<QWidget*>{m_picture, m_pictureDetails, m_save})
            widget->show();
        details.removeLast(); // the program stands below the picture
        setDocument(nullptr);
        showPictureDetails(summary);
    } else if (summary.type == EntryType::Files) {
        setDocument(nullptr);
        const QList<FileDetails> files = entry.files.first(std::min<qsizetype>(entry.files.size(), RowSource::mostFiles));
        m_fileHeading->show(summary, files, details, words);
        m_files->show(summary, files, details, words);
        m_copyPath->setLabel(m_wording(summary.fileCount == 1 ? text::copyPath : text::copyPaths));
        for (Button* button : {m_copyPath, m_open, m_showInFolder})
            button->show();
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
        showProgram(m_programIcon, summary);
    }
    if (summary.searchableInPart)
        notes << m_wording(text::searchableInPart);
    showHeading(summary, details);
    m_note->setText(notes.join(u'\n'));
    m_note->setVisible(!notes.isEmpty());
    m_copyPlain->setVisible(hasFormattingToLeaveOut(entry));
}

void PreviewPane::hideOthers(EntryType type)
{
    const bool isPicture = type == EntryType::Image, isFiles = type == EntryType::Files;
    if (!isPicture) {
        m_picture->clear();
        for (QWidget* widget : std::initializer_list<QWidget*>{m_picture, m_pictureDetails, m_save})
            widget->hide();
        m_pictureProgramIcon->show({}, {});
    }
    if (!isFiles) {
        if (!m_fileHeading->isHidden()) { // nothing of a deleted entry stays
            m_fileHeading->clear();
            m_files->show({}, {}, {}, {});
        }
        for (QWidget* widget : std::initializer_list<QWidget*>{m_fileHeading, m_files, m_copyPath, m_open, m_showInFolder})
            widget->hide();
    }
    m_heading->setVisible(!isFiles);
    m_programIcon->show({}, {}); // shown with the heading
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
    hideOthers(EntryType::Text);
    showHeading(entry, originOf(entry, m_wording, today));
    showProgram(m_programIcon, entry);
    m_note->hide();
    m_copyPlain->hide();
}

void PreviewPane::clear()
{
    setDocument(nullptr);
    hideOthers(EntryType::Text);
    m_title->clear();
    m_details->clear();
    m_note->hide();
    m_copyPlain->hide();
}

void PreviewPane::setPinned(bool pinned)
{
    const QString meaning = m_wording(pinned ? text::unpin : text::pin);
    m_pin->setChecked(pinned);
    m_pin->setToolTip(meaning + QStringLiteral(" (Ctrl+P)"));
    m_pin->setAccessibleName(meaning);
}

void PreviewPane::setKeys(const QString& copy, const QString& copyPlain)
{
    m_copy->setKey(copy);
    m_copyPlain->setKey(copyPlain);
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
