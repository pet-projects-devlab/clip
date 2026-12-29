#pragma once

#include "entry_delegate.hpp"
#include "entry_list.hpp"
#include "main_window.hpp"
#include "service_fixture.hpp"

#include <QApplication>
#include <QElapsedTimer>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTimer>

namespace clip::test {

// Types letters of any alphabet; QTest knows only Latin ones.
inline void typeInto(QWidget* widget, const QString& text)
{
    for (const QChar letter : text) {
        QKeyEvent press(QEvent::KeyPress, 0, Qt::NoModifier, QString(letter));
        QApplication::sendEvent(widget, &press);
        QKeyEvent release(QEvent::KeyRelease, 0, Qt::NoModifier, QString(letter));
        QApplication::sendEvent(widget, &release);
    }
}

// The longest time in which the window's thread handled no events.
class PauseMeter {
public:
    PauseMeter()
    {
        m_clock.start();
        QObject::connect(&m_timer, &QTimer::timeout, &m_timer, [this] { m_longest = std::max(m_longest, m_clock.restart()); });
        m_timer.setTimerType(Qt::PreciseTimer);
        m_timer.start(5);
    }
    qint64 longestMs() const { return std::max(m_longest, m_clock.elapsed()); }
    void restart() { m_longest = 0; m_clock.restart(); }

private:
    QTimer m_timer;
    QElapsedTimer m_clock;
    qint64 m_longest = 0;
};

// The main window on a real history in a temporary folder.
class WindowTest {
public:
    HistoryFile file;
    app::AppearanceSource scheme;
    app::MainWindow::Timings timings;
    app::Outside outside;
    app::Language language = app::Language::Russian;
    app::Clock clock = [] { return QDateTime::currentDateTime(); };
    std::function<void(app::HistoryService&)> beforeOpening;
    std::unique_ptr<app::HistoryService> service;
    std::unique_ptr<app::Wording> wording; // that of the window, to change its language
    std::unique_ptr<app::MainWindow> window;

    // Opens the window and waits until its first list is there.
    void open()
    {
        create();
        REQUIRE(settled());
    }
    void create()
    {
        service = std::make_unique<app::HistoryService>(file.path());
        wording = std::make_unique<app::Wording>(language);
        window = std::make_unique<app::MainWindow>(*service, scheme, *wording, clock, timings, outside);
        if (beforeOpening)
            beforeOpening(*service);
        window->openHistory();
        window->showFresh();
        REQUIRE(QTest::qWaitForWindowActive(window.get()));
    }
    [[nodiscard]] bool settled() { return eventually([&] { return window->isUpToDate(); }); }

    template <class T = QWidget>
    T* child(const char* name) const
    {
        T* found = window->findChild<T*>(QString::fromLatin1(name));
        if (!found)
            FAIL("no child " << name);
        return found;
    }
    QLineEdit* search() const { return child<QLineEdit>("search"); }
    QString label(const char* name) const { return child<QLabel>(name)->text(); }
    app::EntryView* view() const { return child<app::EntryView>("list"); }
    const app::EntryList& list() const { return *static_cast<const app::EntryList*>(view()->model()); }
    QStringList titles() const
    {
        QStringList result;
        for (int row = 0; row < list().rowCount(); ++row)
            result << list().at(row).title;
        return result;
    }
    QString selected() const
    {
        const QModelIndex current = view()->currentIndex();
        if (!current.isValid())
            return {};
        CHECK(view()->selectionModel()->isSelected(current));
        return list().at(current.row()).title;
    }
    void select(const QString& title)
    {
        const auto row = titles().indexOf(title);
        REQUIRE(row >= 0);
        view()->setCurrentIndex(list().index(static_cast<int>(row)));
    }
    void type(const QString& text) { typeInto(search(), text); }
    // Goes to the control with the focus, as from a real keyboard.
    void press(Qt::Key key, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
    {
        REQUIRE(QApplication::focusWidget());
        QTest::keyClick(QApplication::focusWidget(), key, modifiers);
    }
    void click(const char* name) { QTest::mouseClick(child<QPushButton>(name), Qt::LeftButton); }
    void searchFor(const QString& words)
    {
        search()->clear();
        type(words);
        REQUIRE(settled());
    }
};

} // namespace clip::test
