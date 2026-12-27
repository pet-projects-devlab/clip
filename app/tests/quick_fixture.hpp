#pragma once

#include "quick_window.hpp"
#include "recording_window_fixture.hpp"

namespace clip::test {

// The small window beside the main one, both on the same history. The main one is only shown if the test does it.
class QuickTest : public RecordingWindow {
public:
    std::unique_ptr<app::QuickWindow> quick;
    int entries = 32;
    QList<std::pair<qint64, bool>> chosen; // which entry, and whether without formatting

    // As in the program after its start.
    void begin()
    {
        build();
        window->openHistory();
    }
    void build()
    {
        service = std::make_unique<app::HistoryService>(file.path());
        window = std::make_unique<app::MainWindow>(*service, scheme, app::Wording(language), clock, timings, outside);
        beforeOpening(*service);
        makeQuick();
    }
    void makeQuick()
    {
        quick = std::make_unique<app::QuickWindow>(*service, scheme, app::Wording(language), clock, window->pictures(), window->files(),
                                                   window->icons(), entries, quickTimings);
        QObject::connect(recording.get(), &app::Recording::saved, quick.get(), &app::QuickWindow::copySaved);
        QObject::connect(quick.get(), &app::QuickWindow::chosen, quick.get(), [this](qint64 id, bool plain) { chosen << std::pair(id, plain); });
    }
    void show()
    {
        quick->open();
        REQUIRE(QTest::qWaitForWindowActive(quick.get()));
        REQUIRE(isSettled());
    }
    [[nodiscard]] bool isSettled() { return eventually([&] { return quick->isUpToDate(); }); }

    template <class T = QWidget>
    T* part(const char* name) const
    {
        T* found = quick->findChild<T*>(QString::fromLatin1(name));
        if (!found)
            FAIL("no part " << name);
        return found;
    }
    app::EntryView* rows() const { return part<app::EntryView>("quickList"); }
    const app::EntryList& listed() const { return *static_cast<const app::EntryList*>(rows()->model()); }
    QStringList quickTitles() const
    {
        QStringList result;
        for (int row = 0; row < listed().rowCount(); ++row)
            result << listed().at(row).title;
        return result;
    }
    int selectedRow() const { return rows()->currentIndex().row(); }
    QString field() const { return part<QLineEdit>("quickSearch")->text(); }
    QString number() const { return part<QLabel>("quickCount")->text(); }
    QString said(const char* name) const { return part(name)->isVisible() ? part<QLabel>(name)->text() : QString(); }
    void typeWord(const QString& text) { typeInto(part("quickSearch"), text); }
    void hit(Qt::Key key, Qt::KeyboardModifiers modifiers = Qt::NoModifier) { QTest::keyClick(part("quickSearch"), key, modifiers); }
    QPoint middleOf(int row) const { return rows()->visualRect(listed().index(row)).center(); }
    // The titles of the entries chosen since the last call.
    QStringList takeChosen()
    {
        QStringList titles;
        for (const auto& [id, plain] : std::exchange(chosen, {})) {
            const int row = listed().rowOf(id);
            titles << (row < 0 ? QStringLiteral("not in the list") : listed().at(row).title) + (plain ? " plain" : "");
        }
        return titles;
    }

    app::QuickWindow::Timings quickTimings;
};

} // namespace clip::test
