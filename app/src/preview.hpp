#pragma once

#include "controls.hpp"
#include "preview_document.hpp"
#include "wording.hpp"

namespace clip::app {

// Shows one entry: what it is, where it came from and what is in it.
class PreviewPane : public Area {
    Q_OBJECT
public:
    explicit PreviewPane(const Wording& wording, QWidget* parent = nullptr);

    void show(const Entry& entry, const QString& words, QDate today);
    void clear();
    // Only what the list knows about it, because the rest could not be read.
    void showUnread(const EntrySummary& entry, QDate today);
    void setPinned(bool pinned);
    // Copies the text that is marked in the preview. False if there is none.
    bool copySelection();

    void setLook(const Look& look) override;

signals:
    void copyWanted(bool plain);
    void pinWanted();
    void deleteWanted();

private:
    void showHeading(const EntrySummary& entry, const QStringList& details);
    void setDocument(std::unique_ptr<QTextDocument> document);
    void mark(const QString& words);

    const Wording m_wording;
    Look m_look;
    std::unique_ptr<QTextDocument> m_document;
    Label* m_title;
    Label* m_details;
    Button* m_pin;
    Button* m_delete;
    FieldFrame* m_frame;
    PreviewView* m_text;
    Label* m_note;
    Button* m_copy;
    Button* m_copyPlain;
};

} // namespace clip::app
