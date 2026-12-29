#pragma once

#include "file_view.hpp"
#include "picture_view.hpp"
#include "preview_document.hpp"
#include "program_icons.hpp"
#include "wording.hpp"

#include <QScrollArea>
#include <QTimer>

#include <optional>

namespace clip::app {

// Shows one entry: what it is, where it came from and what is in it.
class PreviewPane : public Area {
    Q_OBJECT
public:
    explicit PreviewPane(const Wording& wording, ProgramIcons& icons, QWidget* parent = nullptr);

    // Of a picture entry only the summary is needed. `expectPicture`: another picture than the one shown now follows.
    void show(const Entry& entry, const QString& words, QDate today, bool expectPicture = false);
    void setPicture(const QImage& picture);
    void dropPicture();
    // What is known now of the files that are shown.
    void setFilesNow(const QList<FileNow>& now);
    std::optional<FileDetails> chosenFile() const;
    void focusFiles(); // the list of several files
    bool offersPlain() const; // whether the text can be copied without formatting
    void setWaiting(bool waiting); // for the file that is to be opened or shown
    void clear();
    // Only what the list knows about it, because the rest could not be read.
    void showUnread(const EntrySummary& entry, QDate today);
    void setPinned(bool pinned);
    // Copies the text that is marked in the preview. False if there is none.
    bool copySelection();
    void setKeys(const QString& copy, const QString& copyPlain); // that do now what the buttons do; empty: none

    void setLook(const Look& look) override;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

signals:
    void copyWanted(bool plain);
    void pinWanted();
    void deleteWanted();
    void saveWanted();
    void copyPathWanted();
    void openWanted();
    void showInFolderWanted();

private:
    QWidget* buildPictureDetails();
    void showProgram(ProgramSymbol* symbol, const EntrySummary& entry);
    void showPictureDetails(const EntrySummary& entry);
    void hideOthers(EntryType type); // what belongs to other kinds of entries
    void startAtTop(std::optional<qint64> id); // unless this entry is shown already
    void fit();
    void setLeastHeights(int text, int files);
    void reveal(const QRect& area); // of m_upper
    void revealFocus();
    void revealMatch(); // the first one, away from the edges
    QRect inUpper(const QWidget* widget, const QRect& area) const;
    void contentsChanged(bool hasWords = false);
    void showHeading(const EntrySummary& entry, const QStringList& details);
    void setDocument(std::unique_ptr<QTextDocument> document);
    void mark(const QString& words);

    const Wording m_wording;
    Look m_look;
    std::unique_ptr<QTextDocument> m_document;
    QScrollArea* m_scroll; // everything above the buttons
    QWidget* m_upper; // in it
    // The first match stays in view until the user moves something, because the heights above it can still change:
    // the state of a file, for example, is known only after a while.
    bool m_followsMatch = false;
    QTimer m_settled; // runs until the places inside follow the last change of heights
    bool m_isLow = false; // it scrolls as one; nothing in it scrolls by itself then
    std::optional<qint64> m_shownId;
    ProgramSymbol* m_programIcon; // of a text
    ProgramSymbol* m_pictureProgramIcon;
    QWidget* m_heading;
    Label* m_title;
    Label* m_details;
    Button* m_pin;
    Button* m_delete;
    FieldFrame* m_frame;
    PreviewView* m_text;
    PictureView* m_picture;
    QWidget* m_pictureDetails;
    FileHeading* m_fileHeading;
    FileView* m_files;
    Label* m_dimensions;
    Label* m_format;
    Label* m_data;
    Label* m_program;
    Label* m_note;
    Button* m_copy;
    Button* m_copyPlain;
    Button* m_save;
    Button* m_copyPath;
    Button* m_open;
    Button* m_showInFolder;
};

} // namespace clip::app
