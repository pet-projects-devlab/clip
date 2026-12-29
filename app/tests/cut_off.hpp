#pragma once

#include "controls.hpp"
#include "file_fixture.hpp"

#include <QAbstractButton>
#include <QLabel>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>

namespace clip::test {

// One entry of each kind, with names as long as they can be.
inline QList<NewEntry> eachKind()
{
    NewEntry picture = pictureCopy("not a picture", {30'000, 20'000});
    picture.program = Program{"long", "Очень длинное название программы для обработки фотографий"};
    const FileDetails file{"file:///home/u/" + QByteArray("Очень длинное имя папки и файла ").repeated(8).toPercentEncoding() + "/a.docx", false, 1'000, 1'000};
    return {formattedCopy("договор", "<b>договор</b>"), picture, fileCopy({file}), fileCopy({file, file, file})};
}

inline void fillWithEachKind(HistoryStore& store)
{
    for (const NewEntry& entry : eachKind())
        REQUIRE(store.add(entry));
}

// The texts and buttons that lack the space they ask for, reach out of the window or overlap another one.
// What lies in `scrolling` cannot be cut off.
inline QStringList cutOff(const QWidget& window, const QWidget* scrolling = nullptr)
{
    QList<const QWidget*> controls;
    for (const QWidget* widget : window.findChildren<QWidget*>()) {
        const auto* label = qobject_cast<const QLabel*>(widget);
        if (widget->isVisible() && !(scrolling && scrolling->isAncestorOf(widget))
            && ((label && !label->text().isEmpty()) || qobject_cast<const QAbstractButton*>(widget)))
            controls << widget;
    }
    QStringList wrong;
    const auto name = [](const QWidget* widget) {
        const auto* label = qobject_cast<const QLabel*>(widget);
        return QString("%1 %2 \"%3\"").arg(QString::fromLatin1(widget->metaObject()->className()), widget->objectName(), label ? label->text().left(40) : widget->accessibleName());
    };
    QList<QRect> areas;
    for (const QWidget* control : controls)
        areas << QRect(control->mapTo(&window, QPoint()), control->size());
    for (qsizetype i = 0; i < controls.size(); ++i) {
        const QWidget* control = controls[i];
        const auto* label = qobject_cast<const QLabel*>(control);
        const QSize needed = control->minimumSizeHint();
        const bool isShortened = label && !label->wordWrap() && label->sizePolicy().horizontalPolicy() == QSizePolicy::Ignored;
        if (!isShortened && control->width() < needed.width())
            wrong << QString("%1 is %2 wide instead of %3").arg(name(control)).arg(control->width()).arg(needed.width());
        const int height = label && label->wordWrap() ? std::max(label->heightForWidth(label->width()), needed.height()) : needed.height();
        if (control->height() < height)
            wrong << QString("%1 is %2 high instead of %3").arg(name(control)).arg(control->height()).arg(height);
        if (!window.rect().contains(areas[i]))
            wrong << QString("%1 reaches out to %2, %3").arg(name(control)).arg(areas[i].right()).arg(areas[i].bottom());
        for (qsizetype j = i + 1; j < controls.size(); ++j) {
            if (areas[i].intersects(areas[j]) && !control->isAncestorOf(controls[j]) && !controls[j]->isAncestorOf(control))
                wrong << name(control) + " overlaps " + name(controls[j]);
        }
    }
    return wrong;
}

// That nothing in this window is cut off, or lies outside of what it is in.
inline void checkLook(QWidget* window)
{
    for (QWidget* widget : window->findChildren<QWidget*>()) {
        const auto* label = qobject_cast<QLabel*>(widget);
        const auto* button = qobject_cast<app::Button*>(widget);
        if (!widget->isVisible() || (!label && !button))
            continue;
        INFO(widget->objectName().toStdString() << " " << (label ? label->text() : button->text()).toStdString());
        if (label && label->wordWrap()) {
            CHECK(label->height() >= label->heightForWidth(label->width()));
            for (const QString& word : label->text().split(QRegularExpression("[ /]"))) // a path breaks behind a slash
                CHECK(label->fontMetrics().horizontalAdvance(word) <= label->width());
        } else {
            CHECK(widget->width() >= widget->sizeHint().width());
            CHECK(widget->height() >= widget->sizeHint().height());
        }
        if (button)
            CHECK(button->isWholeLabelShown());
        const QWidget* parent = widget->parentWidget();
        const QRect place = widget->geometry();
        CAPTURE(place.x(), place.y(), place.width(), place.height(), parent->width(), parent->height(), window->width(), window->height());
        CHECK(parent->rect().contains(place));
    }
}

// The same for the main window, whose preview scrolls as one if it is too low.
inline QStringList cutOffInMain(const QWidget& window)
{
    const auto* preview = window.findChild<const QScrollArea*>("previewScroll");
    const auto* files = window.findChild<const QWidget*>("fileView");
    if (preview->verticalScrollBar()->maximum() == 0)
        return cutOff(window, files);
    return cutOff(window, preview) + cutOff(*preview->widget(), files);
}

} // namespace clip::test
