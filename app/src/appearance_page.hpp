#pragma once

#include "controls.hpp"
#include "settings.hpp"
#include "wording.hpp"

#include <QRadioButton>

#include <functional>

class QBoxLayout;
class QHBoxLayout;

namespace clip::app {

// One of the themes, as a small picture of a window in its colours.
class ThemeCard : public QRadioButton, public Themed {
    Q_OBJECT
public:
    ThemeCard(const QString& name, Theme theme, const QString& label, const Look& look);
    void setLook(const Look& look) override;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent*) override;
    bool hitButton(const QPoint& position) const override { return rect().contains(position); }

private:
    QSize sizeFor(double width) const;

    const Theme m_theme;
    Look m_look;
};

// How Clip looks. It keeps nothing itself: every change goes to the settings, and it shows what they say.
class AppearancePage : public QWidget, public Themed {
    Q_OBJECT
public:
    AppearancePage(Settings& settings, const Wording& wording, const Look& look);

    void setLook(const Look& look) override { m_look = look; }

private:
    Label* addLabel(const QString& name, const QString& words, double size, QColor Colours::* colour, QFont::Weight weight = QFont::Normal);
    void addThemes();
    void addRow(const Text& title, QWidget* control);
    template <class T>
    void addChoice(const char* name, const Text& title, T Appearance::* setting, const QList<std::pair<T, QString>>& choices);
    void addSwitch(const char* name, const Text& title, bool Appearance::* setting);
    void change(const std::function<void(Appearance&)>& how);
    void show(); // the settings as they are now

    Settings& m_settings;
    const Wording m_wording;
    Look m_look;
    QBoxLayout* m_rows;
    Label* m_notSaved;
    QList<std::function<void(const Appearance&)>> m_controls; // each shows its setting
};

} // namespace clip::app
