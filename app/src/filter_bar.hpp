#pragma once

#include "clip/history_store.hpp"
#include "controls.hpp"
#include "wording.hpp"

#include <QDate>
#include <QDialog>

#include <functional>
#include <optional>

class QBoxLayout;
class QCalendarWidget;
class QMenu;

namespace clip::app {

class ProgramIcons;

enum class TimeChoice { Any, Today, Yesterday, Last7Days, Last30Days, Dates };

struct Filters {
    std::optional<EntryType> type;
    bool pinned = false;
    TimeChoice time = TimeChoice::Any;
    QDate firstDay, lastDay; // for TimeChoice::Dates
    std::optional<Program> program;
    bool operator==(const Filters&) const = default;
};

// Days are the user's local days, also those of 23 or 25 hours.
Query queryFor(const QString& words, const Filters& filters, QDate today);

class DatesDialog : public QDialog {
    Q_OBJECT
public:
    DatesDialog(QWidget* parent, QDate today, QDate firstDay, QDate lastDay);
    // Makes the contents, also anew: the days chosen in it and the focus stay.
    void fill(const Wording& wording, const Look& look);
    QDate firstDay() const;
    QDate lastDay() const;

private:
    const QDate m_today;
    QDate m_firstDay, m_lastDay; // to begin with
    QCalendarWidget* m_first = nullptr;
    QCalendarWidget* m_last = nullptr;
};

// Lets the user choose the first and the last day; the callback gets them in their order.
DatesDialog* askForDates(QWidget* parent, const Wording& wording, const Look& look, QDate today, QDate firstDay, QDate lastDay,
                         std::function<void(QDate, QDate)> chosen);

class FilterBar : public QWidget, public Themed {
    Q_OBJECT
public:
    explicit FilterBar(const Wording& wording, ProgramIcons& icons, QWidget* parent = nullptr);

    const Filters& filters() const { return m_filters; }
    void clear(); // without a signal
    void showPrograms(const QList<Program>& programs);
    void setToday(QDate today) { m_today = today; }

    void setLook(const Look& look) override;
    QSize minimumSizeHint() const override;

signals:
    void changed();
    void programsWanted();

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    void set(const Filters& filters);
    void showChoice();
    void openTimeMenu();
    void openDates();
    void fillDates();
    void arrange();
    void openMenu(QMenu* menu, Button* under);

    const Wording m_wording;
    ProgramIcons& m_icons;
    Look m_look;
    QDate m_today;
    Filters m_filters;
    QList<std::pair<Button*, std::optional<EntryType>>> m_types;
    Button* m_pinned;
    Button* m_time;
    Button* m_program;
    QWidget* m_left;
    QWidget* m_right;
    QBoxLayout* m_layout;
    QPointer<DatesDialog> m_dates; // while it is open
};

} // namespace clip::app
