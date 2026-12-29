#pragma once

#include <QColor>
#include <QIcon>

class QPainter;
class QRectF;

namespace clip::app {

enum class Icon { Text, Link, Image, File, Search, Pin, Clock, Copy, Trash, Chevron, Close, Warning, Pause, Resume, Menu, Save, Open, ShowInFolder, App, Database, Shield, Plus, Home, Brush, Back, Key };

// Drawn anew for every size and scale, so it is always sharp.
QIcon icon(Icon name, const QColor& colour);
QIcon programIcon();
QIcon trayDrawing(const char* name); // the program's icon in another state

// A drawing with colours of its own, by the name of its file.
void drawShape(QPainter& painter, const QRectF& area, const QString& name);

// What transparent pictures stand on, light in both themes.
void drawChequered(QPainter& painter, const QRectF& area, int square);

} // namespace clip::app
