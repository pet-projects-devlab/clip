#pragma once

#include "help_text.hpp"
#include "theme.hpp"

#include <QTextBrowser>
#include <QTextDocument>

#include <memory>

namespace clip::app {

// Draws a part. The user state of each block of text is the index of its HelpBlock, or -1 for the title and what else is
// not in the file.
std::unique_ptr<QTextDocument> helpDocument(const HelpPart& part, const Look& look, const Wording& wording);

// Shows it. It loads nothing, and copies only plain text.
class HelpView : public QTextBrowser {
    Q_OBJECT
public:
    explicit HelpView(QWidget* parent = nullptr);
    void setLook(const Look& look);

protected:
    QVariant loadResource(int, const QUrl&) override { return {}; }
    QMimeData* createMimeDataFromSelection() const override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void setMargins();

    Look m_look;
};

} // namespace clip::app
