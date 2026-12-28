#pragma once

#include "history_page.hpp"
#include "recording_window_fixture.hpp"
#include "settings_window.hpp"

#include <QDialog>
#include <QMenu>

namespace clip::test {

// The settings beside the main window, on a real history.
class SettingsTest : public RecordingWindow {
public:
    SettingsTest()
    {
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
    QString settingsPath() const { return m_folder.path() + "/clip.conf"; }
    void openSettings(app::SettingsPage shown = app::SettingsPage::History)
    {
        page = std::make_unique<app::SettingsWindow>(*retention, recording.get(), window->icons(), scheme, app::Wording(language), clock);
        page->showPage(shown);
        page->show();
        REQUIRE(QTest::qWaitForWindowActive(page.get()));
        REQUIRE(eventually([&] { return retention->overview() || retention->trouble(); }));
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

    app::Retention::Times times;
    std::unique_ptr<app::Settings> values;
    std::unique_ptr<app::Retention> retention;
    std::unique_ptr<app::SettingsWindow> page;

private:
    QTemporaryDir m_folder;
};

} // namespace clip::test
