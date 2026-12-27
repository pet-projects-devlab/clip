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

    void setLook(const Look& look) override;

private:
    void setDocument(std::unique_ptr<QTextDocument> document);
    void mark(const QString& words);

    const Wording m_wording;
    Look m_look;
    std::unique_ptr<QTextDocument> m_document;
    Label* m_title;
    Label* m_details;
    FieldFrame* m_frame;
    PreviewView* m_text;
    Label* m_note;
};

} // namespace clip::app
