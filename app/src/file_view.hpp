#pragma once

#include "file_types.hpp"
#include "marked_text.hpp"
#include "row_contents.hpp"

#include <QLayout>
#include <QListView>
#include <QScrollArea>

namespace clip::app {

class ProgramIcons;
class ProgramSymbol;

// The folder of a file as people read it: the home folder is "~".
QString shownFolder(const QByteArray& uri);

// Type, name and state of the copied files, above the rest of their preview.
class FileHeading : public QWidget {
    Q_OBJECT
public:
    explicit FileHeading(const Wording& wording, ProgramIcons& icons, QWidget* parent = nullptr);

    // `details`: when and where they were copied.
    void show(const EntrySummary& entry, const QList<FileDetails>& files, const QStringList& details, const QString& words);
    void clear();
    void setNow(const QList<FileNow>& now);

private:
    class Types;

    const Wording m_wording;
    EntrySummary m_entry;
    RowFiles m_files;
    Types* m_types;
    MarkedText* m_name;
    ProgramSymbol* m_program; // for several files; that of one stands in the table
    Label* m_second;
    Label* m_state;
};

// The files of an entry with several, each with its state.
class FileList : public QListView, public Themed {
    Q_OBJECT
public:
    enum Role { DetailsRole = Qt::UserRole, FolderRole, StateRole };

    explicit FileList(const Wording& wording, QWidget* parent = nullptr);

    // The first one is chosen, or the first one with a word of the search in it.
    void show(const QList<FileDetails>& files, const QString& words);
    void setNow(const QList<FileNow>& now);
    const QString& words() const { return m_words; }

    void setLook(const Look& look) override;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;
    void setWhole(bool isWhole); // as high as all of its rows
    void keyboardSearch(const QString&) override {}

protected:
    void resizeEvent(QResizeEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    // Always exactly one file.
    QItemSelectionModel::SelectionFlags selectionCommand(const QModelIndex& index, const QEvent*) const override
    {
        return index.isValid() ? QItemSelectionModel::ClearAndSelect : QItemSelectionModel::NoUpdate;
    }

private:
    class Model;
    class Delegate;

    int rowHeight() const;
    void fitHeight();

    const Wording m_wording;
    Model* m_model;
    Look m_look;
    QString m_words;
    bool m_isWhole = false;
};

// What is known of the copied files. In a window too low for it, it scrolls.
class FileView : public QScrollArea {
    Q_OBJECT
public:
    explicit FileView(const Wording& wording, ProgramIcons& icons, QWidget* parent = nullptr);

    void show(const EntrySummary& entry, const QList<FileDetails>& files, const QStringList& details, const QString& words);
    void setNow(const QList<FileNow>& now) { m_list->setNow(now); }
    // The file that the user has chosen; the only one if there is one.
    std::optional<FileDetails> chosen() const;
    // Where the words of the search are found, unless the heading above shows them already; null if nowhere.
    std::pair<const QWidget*, QRect> found() const;
    // Whether something around it scrolls instead of it. It should be as high then as heightFor() says.
    void setWhole(bool isWhole);
    int heightFor(int width) const { return widget()->layout()->minimumHeightForWidth(width); }

private:
    QWidget* buildRow(const Text& meaning, QWidget* value);

    const Wording m_wording;
    QList<FileDetails> m_files;
    QString m_words;
    QWidget* m_table;
    MarkedText* m_folder;
    Label* m_size;
    Label* m_changed;
    ProgramSymbol* m_program;
    Label* m_copied;
    QList<QWidget*> m_rows; // folder, size, changed, copied
    FileList* m_list;
    Label* m_more;
};

} // namespace clip::app
