#pragma once

#include "controls.hpp"
#include "wording.hpp"

#include <QImage>
#include <QPixmap>
#include <QTimer>

namespace clip::app {

// Where a picture is drawn: as large as the area allows, but never more than one pixel of the screen for one of its own.
// `scale` is the number of pixels in a unit of the desktop.
QRectF fitted(QSize picture, const QRectF& area, double scale);

// Shows a whole picture in a frame, or says why there is none.
class PictureView : public QWidget, public Themed {
    Q_OBJECT
public:
    explicit PictureView(const Wording& wording, QWidget* parent = nullptr);

    // A picture is on its way. It says so only if that takes a moment.
    void expect();
    void setPicture(const QImage& picture); // null if it cannot be shown
    void clear();

    bool hasPicture() const { return !m_picture.isNull(); }
    const QImage& picture() const { return m_picture; }
    QRectF pictureArea() const;

    void setLook(const Look& look) override;

protected:
    void paintEvent(QPaintEvent*) override;

private:
    void say(const Text* sentence); // null: nothing

    const Wording m_wording;
    Look m_look;
    QImage m_picture;
    QPixmap m_reduced; // to the size in which it was drawn last
    Symbol* m_symbol; // in place of a picture that cannot be shown
    Label* m_note;
    const Text* m_sentence = nullptr; // in the note
    QTimer m_patience;
};

} // namespace clip::app
