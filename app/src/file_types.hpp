#pragma once

#include "wording.hpp"

#include <QColor>
#include <QList>

class QFont;
class QPainter;
class QRectF;

namespace clip::app {

// What the name of a file says about it. The file itself is not looked at.
struct FileType {
    const Text* words = nullptr; // may have a place for the letters
    QString letters;             // the extension in capitals; empty if there is none that could be shown
    QColor band;                 // behind the letters
    bool isFolder = false;
};
FileType typeOf(const QString& name, bool isFolder);
QString wordsOf(const FileType& type, const Wording& wording); // документ Word

// Every colour that can stand behind the white letters.
QList<QColor> bandColours();

// A sheet of paper with the letters, or a folder.
void drawFileType(QPainter& painter, const QRectF& area, const FileType& type, const QFont& font);

// Name and folder of an address, for people to read.
struct FilePlace {
    QString name;
    QString folder;
};
FilePlace placeOf(QByteArray uri);

} // namespace clip::app
