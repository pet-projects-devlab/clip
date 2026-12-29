#pragma once

#include "history_page.hpp"
#include "played_paste.hpp"
#include "recording_window_fixture.hpp"
#include "settings_window.hpp"

#include <QDialog>
#include <QDir>
#include <QMenu>
#include <QRegularExpression>

namespace clip::test {

class ChosenHotkeys : public app::Hotkeys {
public:
    Kind kind() const override { return present; }
    app::HotkeyState state(app::Function function) const override { return function == app::Function::Quick ? quick : history; }
    void set(const app::HotkeyState& forQuick, const app::HotkeyState& forHistory)
    {
        quick = forQuick;
        history = forHistory;
        emit changed();
    }

    Kind present = Kind::Plasma;
    app::HotkeyState quick{.works = app::defaultHotkey(app::Function::Quick), .isTaken = false, .owner = {}};
    app::HotkeyState history{.works = app::defaultHotkey(app::Function::History), .isTaken = false, .owner = {}};
};

// The settings beside the main window, on a real history.
class SettingsTest : public RecordingWindow {
    const QTemporaryDir m_folder; // before what uses it

public:
    SettingsTest()
    {
        REQUIRE(QDir().mkpath(m_folder.path() + "/config"));
        beforeOpening = [this, before = beforeOpening](app::HistoryService& service) {
            before(service);
            values = std::make_unique<app::Settings>(settingsPath());
            retention = std::make_unique<app::Retention>(service, recording.get(), *values, times);
            window->attach(*retention);
        };
    }
    ~SettingsTest()
    {
        page.reset();
        retention.reset();
    }
    QString settingsPath() const { return m_folder.path() + "/config/clip.conf"; }
    QString userFolder() const { return m_folder.path() + "/user"; } // of the autostart
    QString systemFolder() const { return m_folder.path() + "/system"; }
    void openSettings(app::SettingsPage shown = app::SettingsPage::History)
    {
        page = std::make_unique<app::SettingsWindow>(
            app::GeneralPage::Sources{.settings = *values, .autostart = autostart, .hotkeys = hotkeys, .recording = recording.get(), .paste = paste,
                                      .isGnome = isGnome, .isPlasmaWayland = isPlasmaWayland, .desktop = isGnome ? "GNOME, Wayland" : "KDE Plasma, Wayland"},
            *retention, window->icons(), scheme, app::Wording(language), clock);
        page->showPage(shown);
        page->show();
        REQUIRE(QTest::qWaitForWindowActive(page.get()));
        REQUIRE(eventually([&] { return shown == app::SettingsPage::General || retention->overview() || retention->trouble(); }));
    }
    template <class T = QWidget>
    T* part(const char* name) const
    {
        T* found = page->findChild<T*>(QString::fromLatin1(name));
        if (!found)
            FAIL("no part " << name);
        return found;
    }
    QString said(const char* name) const
    {
        const auto* label = part<QLabel>(name);
        return label->isVisible() ? label->text() : QString();
    }
    // The open question, and what it says as soon as it knows.
    QDialog* dialog() const { return qobject_cast<QDialog*>(QApplication::activeModalWidget()); }
    QString question()
    {
        REQUIRE(eventually([&] { return dialog() && !dialog()->findChild<QLabel*>("question")->text().isEmpty(); }));
        return dialog()->findChild<QLabel*>("question")->text();
    }
    void answer(const char* button)
    {
        REQUIRE(dialog());
        const QPointer<QDialog> open = dialog();
        open->findChild<QPushButton*>(QString::fromLatin1(button))->click();
        REQUIRE(eventually([&] { return !open; }));
    }
    void choose(const char* button, const QString& value)
    {
        part<QPushButton>(button)->click();
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        REQUIRE(menu);
        QStringList all;
        for (QAction* action : menu->actions()) {
            all << action->text();
            if (action->text() != value)
                continue;
            action->trigger();
            menu->close();
            return;
        }
        menu->close();
        FAIL("no choice " << value.toStdString() << " in " << all.join(", ").toStdString());
    }
    QStringList stored()
    {
        QStringList result;
        std::binary_semaphore done(0);
        service->occupy([&](HistoryStore* store) {
            for (const EntrySummary& entry : listed(*store))
                result << (entry.imageSize ? QString("picture %1").arg(entry.imageSize->width()) : entry.title);
            done.release();
        });
        done.acquire();
        result.sort();
        return result;
    }

    ChosenHotkeys hotkeys;
    PlayedPasteDesktop paste;
    const app::Autostart autostart{userFolder(), {systemFolder()}};
    bool isGnome = false, isPlasmaWayland = true;
    app::Retention::Times times;
    std::unique_ptr<app::Settings> values;
    std::unique_ptr<app::Retention> retention;
    std::unique_ptr<app::SettingsWindow> page;
};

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

} // namespace clip::test
