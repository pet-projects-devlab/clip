#include "file_view.hpp"
#include "entry_list.hpp"
#include "program_icons.hpp"

#include "clip/text_match.hpp"

#include <QApplication>
#include <QBoxLayout>
#include <QDir>
#include <QFile>
#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QStyledItemDelegate>

namespace clip::app {

namespace {

struct StateWords {
    QString text;
    QColor Colours::* colour = &Colours::mute;
};

QString withTick(const QString& text) { return QStringLiteral("✓ ") + text; }

StateWords stateOfOne(const RowFiles& files, const Wording& wording)
{
    const FileDetails& file = files.files[0];
    const FileNow& now = files.now[0];
    switch (now.state) {
    case FileState::Unknown: break;
    case FileState::Unchanged: return {withTick(wording(text::stateUnchanged)), &Colours::acc};
    case FileState::InPlace: return {withTick(wording(files.isFolder(0) ? text::stateFolderInPlace : text::stateInPlace)), &Colours::acc};
    case FileState::Changed:
        if (file.isFolder.value_or(now.isFolder) != now.isFolder)
            return {wording(text::stateReplaced), &Colours::later};
        return {wording(text::stateChanged, wording.size(now.size.value_or(0)), wording.fullMoment(QDateTime::fromMSecsSinceEpoch(now.modifiedMs.value_or(0)))), &Colours::later};
    case FileState::NotFound: return {wording(files.isFolder(0) ? text::stateFolderNotFound : text::stateNotFound), &Colours::later};
    case FileState::NotChecked:
        return {wording(FileChecker::localPath(file.uri) ? text::stateNotChecked : text::stateElsewhere), &Colours::later};
    }
    return {wording(text::stateChecking)};
}

// `beyond`: how many more there are that are never checked.
StateWords stateOfSeveral(const RowFiles& files, qint64 beyond, const Wording& wording)
{
    QStringList parts;
    const auto add = [&](qint64 count, const Text& words) {
        if (count > 0)
            parts << wording(words, wording.number(count));
    };
    const int unknown = files.count(FileState::Unknown), notChecked = files.count(FileState::NotChecked);
    add(files.count(FileState::NotFound), text::someNotFound);
    add(files.count(FileState::Changed), text::someChanged);
    if (unknown == 0 || notChecked > 0)
        add(notChecked + beyond, text::someNotChecked);
    if (!parts.isEmpty())
        return {parts.join(QStringLiteral("; ")), &Colours::later};
    if (unknown > 0)
        return {wording(text::stateChecking)};
    return {withTick(wording(text::allInPlace)), &Colours::acc};
}

// Beside the line that names the program.
QWidget* withProgram(ProgramSymbol* symbol, QWidget* line)
{
    auto* both = new QWidget;
    auto* columns = new QHBoxLayout(both);
    setMeasures(columns, {}, 6);
    auto* first = new QVBoxLayout; // in the middle of the first line
    setMeasures(first, {0, 2, 0, 0}, 0);
    first->addWidget(symbol, 0, Qt::AlignTop);
    columns->addLayout(first);
    columns->addWidget(line, 1);
    return both;
}

QString capital(QString text)
{
    if (!text.isEmpty())
        text[0] = text[0].toUpper();
    return text;
}

bool isFound(const QString& text, const QString& words) { return !words.isEmpty() && !matches(text, words).isEmpty(); }

bool isFoundIn(const QModelIndex& file, const QString& words)
{
    return isFound(file.data().toString(), words) || isFound(file.data(FileList::FolderRole).toString(), words);
}

// A coloured ground with round corners.
class Note : public QWidget, public Themed {
public:
    explicit Note(const Wording& wording) : m_wording(wording), m_look(false, QApplication::font())
    {
        auto* columns = new QHBoxLayout(this);
        setMeasures(columns, {14, 12, 14, 12}, 14);
        columns->addWidget(new Symbol(Icon::Link, &Colours::ink), 0, Qt::AlignTop);
        auto* label = new Label(QStringLiteral("fileNote"), 14, &Colours::ink);
        label->setWordWrap(true);
        m_wording.keep(this, [this, label] { label->setText(m_wording(text::onlyPathKept)); });
        columns->addWidget(label, 1);
    }
    void setLook(const Look& look) override
    {
        m_look = look;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(m_look.colours().accbg);
        painter.drawRoundedRect(rect(), m_look.px(8), m_look.px(8));
    }

private:
    const Wording m_wording;
    Look m_look;
};

} // namespace

QString shownFolder(const QByteArray& uri)
{
    const QString folder = placeOf(uri).folder, home = QDir::homePath();
    if (home == u"/" || !FileChecker::localPath(uri) || !folder.startsWith(home))
        return folder;
    const QString rest = folder.sliced(home.size());
    return rest.isEmpty() || rest.startsWith(u'/') ? u'~' + rest : folder;
}

class FileHeading::Types : public QWidget, public Themed {
public:
    explicit Types(const FileHeading& heading) : m_heading(heading), m_look(false, QApplication::font()) {}
    void setLook(const Look& look) override
    {
        m_look = look;
        setFixedSize(look.px(56), look.px(70));
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        QList<DrawnFile> drawn;
        for (qsizetype i = 0; i < std::min<qsizetype>(m_heading.m_files.files.size(), 2); ++i)
            drawn << DrawnFile{rowFileType(m_heading.m_entry, &m_heading.m_files, i), m_heading.m_files.now[i].state == FileState::NotFound};
        drawFiles(painter, QRectF(rect()).center(), m_look.px(drawn.size() == 1 ? 56 : 45), drawn, m_look.font(13));
    }

private:
    const FileHeading& m_heading;
    Look m_look;
};

FileHeading::FileHeading(const Wording& wording, ProgramIcons& icons, QWidget* parent)
    : QWidget(parent), m_wording(wording), m_types(new Types(*this)), m_name(new MarkedText(QStringLiteral("fileName"), 17, QFont::DemiBold, 2)),
      m_program(new ProgramSymbol(QStringLiteral("filesProgramIcon"), icons, 16)), m_second(new Label(QStringLiteral("fileType"), 14, &Colours::mute)),
      m_state(new Label(QStringLiteral("fileState"), 13, &Colours::mute, QFont::DemiBold))
{
    auto* columns = new QHBoxLayout(this);
    setMeasures(columns, {}, 16);
    columns->addWidget(m_types, 0, Qt::AlignTop);
    auto* rows = new QVBoxLayout;
    setMeasures(rows, {}, 3);
    rows->addWidget(m_name);
    for (Label* label : {m_second, m_state}) {
        label->setWordWrap(true);
        QSizePolicy policy = label->sizePolicy();
        policy.setHorizontalPolicy(QSizePolicy::Ignored);
        label->setSizePolicy(policy);
        rows->addWidget(label == m_second ? withProgram(m_program, label) : label);
    }
    rows->addStretch();
    columns->addLayout(rows, 1);
}

void FileHeading::show(const EntrySummary& entry, const QList<FileDetails>& files, const QStringList& details, const QString& words)
{
    m_entry = entry;
    m_files.position = entry.position;
    m_files.files = files;
    const bool isOne = entry.fileCount == 1;
    m_name->setText(isOne ? placeOf(files[0].uri).name : m_wording.count(text::files, entry.fileCount), isOne ? words : QString());
    if (!isOne) {
        QStringList second = details;
        if (entry.filesSize)
            second << m_wording(text::sizeTogether, m_wording.size(*entry.filesSize));
        m_second->setText(second.join(QStringLiteral(" · ")));
    }
    m_program->show(isOne ? std::nullopt : entry.program, m_wording(text::activeWhenCopied, shortened(programName(entry, m_wording), 100)));
    setNow(QList<FileNow>(files.size()));
    setVisible(true);
}

void FileHeading::clear()
{
    m_entry = {};
    m_files = {};
    m_name->setText({}, {});
    m_program->show({}, {});
    m_second->clear();
    m_state->clear();
}

void FileHeading::setNow(const QList<FileNow>& now)
{
    if (now.size() != m_files.files.size())
        return;
    m_files.now = now;
    const bool isOne = m_entry.fileCount == 1;
    if (isOne) // whether it is a folder may be known only now
        m_second->setText(capital(wordsOf(rowFileType(m_entry, &m_files, 0), m_wording)));
    const StateWords state = isOne ? stateOfOne(m_files, m_wording) : stateOfSeveral(m_files, m_entry.fileCount - now.size(), m_wording);
    m_state->setColour(state.colour);
    m_state->setText(state.text);
    m_types->update();
}

class FileList::Model : public QAbstractListModel {
public:
    Model(const Wording& wording, QObject* parent) : QAbstractListModel(parent), m_wording(wording) {}

    void show(const QList<FileDetails>& files)
    {
        beginResetModel();
        m_files.files = files;
        m_files.now = QList<FileNow>(files.size());
        endResetModel();
    }
    void setNow(const QList<FileNow>& now) { m_files.now = now; }
    const RowFiles& files() const { return m_files; }

    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : static_cast<int>(m_files.files.size()); }
    QVariant data(const QModelIndex& index, int role) const override
    {
        const FileDetails& file = m_files.files[index.row()];
        switch (role) {
        case Qt::DisplayRole: return placeOf(file.uri).name;
        case FolderRole: return shownFolder(file.uri);
        case DetailsRole: return details(index.row());
        case StateRole: return state(m_files.now[index.row()].state);
        case Qt::ToolTipRole:
            return QStringLiteral("<qt>%1<br>%2</qt>").arg(placeOf(file.uri).name.toHtmlEscaped(), details(index.row()).toHtmlEscaped());
        case Qt::AccessibleTextRole: {
            QStringList parts{placeOf(file.uri).name, details(index.row()), state(m_files.now[index.row()].state)};
            parts.removeAll({});
            return parts.join(QStringLiteral(", "));
        }
        default: return {};
        }
    }

private:
    QString details(int row) const
    {
        const FileDetails& file = m_files.files[row];
        QStringList parts{shownFolder(file.uri)};
        if (file.size && !m_files.isFolder(row))
            parts << m_wording.size(*file.size);
        parts.removeAll({});
        return parts.join(QStringLiteral(" · "));
    }
    QString state(FileState state) const
    {
        switch (state) {
        case FileState::Unknown: break;
        case FileState::Unchanged:
        case FileState::InPlace: return m_wording(text::shortInPlace);
        case FileState::Changed: return m_wording(text::shortChanged);
        case FileState::NotFound: return m_wording(text::shortNotFound);
        case FileState::NotChecked: return m_wording(text::shortNotChecked);
        }
        return {};
    }

    const Wording m_wording;
    RowFiles m_files;
};

class FileList::Delegate : public QStyledItemDelegate {
public:
    explicit Delegate(FileList& list) : QStyledItemDelegate(&list), m_list(list) {}

    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override { return {1, m_list.rowHeight()}; }

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        const Look& look = m_list.m_look;
        const Colours& colours = look.colours();
        const QRect row = option.rect;
        const bool isSelected = option.state.testFlag(QStyle::State_Selected);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(option.state.testFlag(QStyle::State_HasFocus) ? QPen(colours.acc, 2) : QPen(Qt::NoPen));
        painter->setBrush(isSelected ? QBrush(colours.accbg) : QBrush(Qt::NoBrush));
        painter->drawRoundedRect(QRectF(row).adjusted(1, 1, -1, -1), look.px(6), look.px(6));

        const RowFiles& files = m_list.m_model->files();
        const FileState state = files.now[index.row()].state;
        const FileType type = typeOf(index.data().toString(), files.isFolder(index.row()));
        const QRectF symbol(row.left() + look.px(8), row.top(), look.px(28), row.height());
        drawFiles(*painter, symbol.center(), look.px(24), {{type, state == FileState::NotFound}}, look.font(13));

        const int left = row.left() + look.px(48), width = row.right() - look.px(10) - left;
        const QFont titleFont = look.font(14), detailsFont = look.font(13), stateFont = look.font(13, QFont::DemiBold);
        const int titleHeight = QFontMetrics(titleFont).height(), detailsHeight = QFontMetrics(detailsFont).height();
        const int top = row.top() + (row.height() - titleHeight - detailsHeight) / 2;
        drawMarkedLine(*painter, {left, top, width, titleHeight}, index.data().toString(), m_list.m_words, titleFont, colours, colours.ink);

        // The state always stays readable; the folder gives way.
        const QString words = index.data(StateRole).toString(), details = index.data(DetailsRole).toString();
        const QString between = words.isEmpty() || details.isEmpty() ? QString() : QStringLiteral(" · ");
        const QFontMetrics metrics(detailsFont);
        const int stateWidth = QFontMetrics(stateFont).horizontalAdvance(words), betweenWidth = metrics.horizontalAdvance(between);
        const int detailsWidth = std::min(metrics.horizontalAdvance(details) + 1, std::max(width - stateWidth - betweenWidth, 0));
        QRect line(left, top + titleHeight, detailsWidth, detailsHeight);
        drawMarkedLine(*painter, line, details, m_list.m_words, detailsFont, colours, colours.mute, index.data(FolderRole).toString().size());
        const auto write = [&](const QString& text, const QFont& font, int width, const QColor& colour) {
            line = QRect(line.right() + 1, line.top(), width + 1, detailsHeight);
            painter->setFont(font);
            painter->setPen(colour);
            painter->drawText(line, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, text);
            line.setWidth(width);
        };
        write(between, detailsFont, betweenWidth, colours.mute);
        const bool isGood = state == FileState::Unchanged || state == FileState::InPlace;
        write(words, stateFont, stateWidth, !isGood ? colours.later : isSelected ? colours.ink : colours.acc);
        painter->restore();
    }

private:
    FileList& m_list;
};

FileList::FileList(const Wording& wording, QWidget* parent)
    : QListView(parent), m_wording(wording), m_model(new Model(wording, this)), m_look(false, QApplication::font())
{
    setObjectName(QStringLiteral("fileList"));
    m_wording.keep(this, [this] { setAccessibleName(m_wording(text::kindFiles)); });
    setModel(m_model);
    setItemDelegate(new Delegate(*this));
    setFrameShape(NoFrame);
    setSelectionMode(SingleSelection);
    setEditTriggers(NoEditTriggers);
    setVerticalScrollMode(ScrollPerPixel);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setResizeMode(Adjust);
    setUniformItemSizes(true);
    setTabKeyNavigation(false);
    viewport()->setAutoFillBackground(false); // it stands on the ground of the pane
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
}

int FileList::rowHeight() const
{
    return std::max(m_look.px(44), QFontMetrics(m_look.font(14)).height() + QFontMetrics(m_look.font(13)).height() + m_look.px(6));
}

QSize FileList::sizeHint() const
{
    return {1, std::min(m_model->rowCount(), 3) * rowHeight()};
}

QSize FileList::minimumSizeHint() const
{
    return {1, (m_isWhole ? m_model->rowCount() : std::min(m_model->rowCount(), 2)) * rowHeight()};
}

void FileList::setWhole(bool isWhole)
{
    if (std::exchange(m_isWhole, isWhole) != isWhole)
        updateGeometry();
}

void FileList::fitHeight()
{
    setMaximumHeight(std::max(m_model->rowCount(), 1) * rowHeight());
    updateGeometry();
}

void FileList::setLook(const Look& look)
{
    m_look = look;
    fitHeight();
    doItemsLayout();
}

void FileList::show(const QList<FileDetails>& files, const QString& words)
{
    // The same files again, because the theme or the day has changed, keep the one that was chosen.
    const bool isSame = files == m_model->files().files && words == m_words;
    const int before = currentIndex().row();
    m_words = words;
    m_model->show(files);
    fitHeight();
    int row = isSame ? before : 0;
    if (!isSame) {
        for (int i = 0; i < files.size(); ++i) {
            if (isFoundIn(m_model->index(i), words)) {
                row = i;
                break;
            }
        }
    }
    setCurrentIndex(m_model->index(std::max(row, 0)));
    scrollTo(currentIndex());
}

void FileList::setNow(const QList<FileNow>& now)
{
    if (now.size() != m_model->rowCount())
        return;
    m_model->setNow(now);
    viewport()->update();
}

void FileList::resizeEvent(QResizeEvent* event)
{
    QListView::resizeEvent(event);
    if (currentIndex().isValid())
        scrollTo(currentIndex());
}

void FileList::keyPressEvent(QKeyEvent* event)
{
    QListView::keyPressEvent(event);
    // At its ends the view hands the arrows on; they would then move in the list of entries.
    if (const int key = event->key(); key == Qt::Key_Up || key == Qt::Key_Down || key == Qt::Key_PageUp || key == Qt::Key_PageDown)
        event->accept();
}

FileView::FileView(const Wording& wording, ProgramIcons& icons, QWidget* parent)
    : QScrollArea(parent), m_wording(wording), m_table(new QWidget),
      m_folder(new MarkedText(QStringLiteral("fileFolder"), 14, QFont::Normal, 4)), m_size(new Label(QStringLiteral("fileSize"), 14, &Colours::ink)),
      m_changed(new Label(QStringLiteral("fileChanged"), 14, &Colours::ink)), m_program(new ProgramSymbol(QStringLiteral("fileProgramIcon"), icons, 16)),
      m_copied(new Label(QStringLiteral("fileCopied"), 14, &Colours::ink)),
      m_list(new FileList(wording)), m_more(new Label(QStringLiteral("moreFiles"), 13, &Colours::mute))
{
    setObjectName(QStringLiteral("fileView"));
    m_wording.keep(this, [this] { setAccessibleName(m_wording(text::kindFiles)); });
    setFrameShape(NoFrame);
    setWidgetResizable(true);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setLeastSize(this, 0, 48);
    setProperty(FocusRing::wanted, true);
    // A stop for the keyboard only while there is something to scroll.
    setFocusPolicy(Qt::NoFocus);
    connect(verticalScrollBar(), &QScrollBar::rangeChanged, this, [this](int, int most) { setFocusPolicy(most > 0 ? Qt::StrongFocus : Qt::NoFocus); });

    auto* table = new QVBoxLayout(m_table);
    table->setContentsMargins(0, 0, 0, 0);
    table->setSpacing(0);
    m_copied->setWordWrap(true);
    m_rows = {buildRow(text::labelFolder, m_folder), buildRow(text::labelSize, m_size), buildRow(text::labelChanged, m_changed),
              buildRow(text::labelCopied, withProgram(m_program, m_copied))};
    for (QWidget* row : m_rows)
        table->addWidget(row);

    auto* content = new QWidget;
    auto* rows = new QVBoxLayout(content);
    setMeasures(rows, {}, 12);
    rows->addWidget(m_table);
    rows->addWidget(m_list, 1);
    rows->addWidget(m_more);
    rows->addWidget(new Note(wording));
    rows->addStretch(0);
    setWidget(content);
    for (QWidget* widget : {content, viewport()})
        widget->setAutoFillBackground(false); // both stand on the ground of the pane
}

std::optional<FileDetails> FileView::chosen() const
{
    const int row = m_list->isHidden() ? 0 : m_list->currentIndex().row();
    return row >= 0 && row < m_files.size() ? std::optional(m_files[row]) : std::nullopt;
}

std::pair<const QWidget*, QRect> FileView::found() const
{
    if (!m_list->isHidden()) {
        const QModelIndex file = m_list->currentIndex();
        return isFoundIn(file, m_words) ? std::pair<const QWidget*, QRect>(m_list->viewport(), m_list->visualRect(file)) : std::pair<const QWidget*, QRect>();
    }
    if (m_files.isEmpty() || isFound(placeOf(m_files[0].uri).name, m_words) || !isFound(m_folder->text(), m_words))
        return {};
    return {m_folder, m_folder->rect()};
}

void FileView::setWhole(bool isWhole)
{
    m_list->setWhole(isWhole);
    setVerticalScrollBarPolicy(isWhole ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded);
}

QWidget* FileView::buildRow(const Text& meaning, QWidget* value)
{
    auto* row = new QWidget;
    auto* rows = new QVBoxLayout(row);
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setSpacing(0);
    auto* columns = new QHBoxLayout;
    setMeasures(columns, {0, 5, 0, 5}, 0);
    auto* label = new Label({}, 14, &Colours::mute);
    m_wording.keep(label, [this, label, &meaning] { label->setText(m_wording(meaning)); });
    setLeastSize(label, 120, 0);
    columns->addWidget(label, 0, Qt::AlignTop);
    columns->addWidget(value, 1);
    rows->addLayout(columns);
    auto* line = new Area(&Colours::line);
    line->setFixedHeight(1);
    rows->addWidget(line);
    return row;
}

void FileView::show(const EntrySummary& entry, const QList<FileDetails>& files, const QStringList& details, const QString& words)
{
    m_files = files;
    m_words = words;
    const bool isOne = entry.fileCount == 1;
    m_table->setVisible(isOne);
    m_list->setVisible(!isOne);
    m_more->setVisible(entry.fileCount > files.size());
    m_more->setText(m_wording(text::andMoreUnchecked, m_wording.number(entry.fileCount - files.size())));
    m_program->show(isOne ? entry.program : std::nullopt, m_wording(text::activeWhenCopied, shortened(programName(entry, m_wording), 100)));
    if (isOne) {
        const FileDetails& file = files[0];
        const QString folder = shownFolder(file.uri);
        const bool hasSize = file.size && !file.isFolder.value_or(false);
        m_folder->setText(folder, words);
        m_size->setText(hasSize ? m_wording.size(*file.size) : QString());
        m_changed->setText(file.modifiedMs ? m_wording.fullMoment(QDateTime::fromMSecsSinceEpoch(*file.modifiedMs)) : QString());
        m_copied->setText(details.join(QStringLiteral(" · ")));
        m_rows[0]->setVisible(!folder.isEmpty());
        m_rows[1]->setVisible(hasSize);
        m_rows[2]->setVisible(file.modifiedMs.has_value());
        m_list->show({}, {});
    } else {
        m_folder->setText({}, {});
        for (Label* label : {m_size, m_changed, m_copied})
            label->clear();
        m_list->show(files, words);
    }
    verticalScrollBar()->setValue(0);
    setVisible(true);
}

} // namespace clip::app
