#pragma once

#include "clip/history_store.hpp"
#include "theme.hpp"

#include <QTextDocument>
#include <QTextEdit>

#include <memory>

namespace clip::app {

// What can be shown of an entry.
struct Preview {
    std::unique_ptr<QTextDocument> document; // null if there is nothing to show
    bool isFormatted = false;
    bool isTooComplex = false; // there is formatting, but it is not shown
    bool isCut = false;        // only the beginning
    qint64 characters = 0;     // of the whole text
};

// Builds a document that never asks for anything outside of itself, has no colours of its own and is quick to lay out.
Preview previewOf(const Entry& entry, const Look& look);

// The first plain text of an entry, null if there is none.
QString plainTextOf(const Entry& entry);

// Shows a document. Text can be selected and copied, nothing else.
class PreviewView : public QTextEdit {
    Q_OBJECT
public:
    explicit PreviewView(QWidget* parent = nullptr);

protected:
    QMimeData* createMimeDataFromSelection() const override;
};

} // namespace clip::app
