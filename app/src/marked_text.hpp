#pragma once

#include "controls.hpp"

#include <limits>

class QTextLayout;

namespace clip::app {

// Draws one line, cut with an ellipsis where it does not fit, with the words of the search marked.
// Only the first `searchable` characters are searched, because the rest was added by the window.
void drawMarkedLine(QPainter& painter, const QRect& area, const QString& text, const QString& words, const QFont& font,
                    const Colours& colours, const QColor& ink, qsizetype searchable = std::numeric_limits<qsizetype>::max());

// A name of any kind and length: broken anywhere if it must be, with the words of the search marked. Values are never
// taken for formatting. What does not fit into the lines is in the tool tip.
class MarkedText : public QWidget, public Themed {
    Q_OBJECT
public:
    MarkedText(const QString& name, double size, QFont::Weight weight, int mostLines, QWidget* parent = nullptr);

    void setText(const QString& text, const QString& words);
    const QString& text() const { return m_text; }

    void setLook(const Look& look) override;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;
    int heightForWidth(int width) const override;

protected:
    void paintEvent(QPaintEvent*) override;

private:
    QFont textFont() const { return m_look.font(m_size, m_weight); }
    // How many lines the text needs, at most those allowed, and where the last of them starts.
    struct Broken {
        int lines = 1;
        qsizetype last = 0;
        bool isCut = false;
    };
    Broken broken(QTextLayout& layout, int width) const;

    const double m_size;
    const QFont::Weight m_weight;
    const int m_mostLines;
    Look m_look;
    QString m_text;
    QString m_words;
};

} // namespace clip::app
