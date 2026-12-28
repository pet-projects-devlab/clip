#pragma once

#include "controls.hpp"
#include "desktop_entries.hpp"

#include <QFutureWatcher>
#include <QHash>
#include <QPixmap>
#include <QTimer>

#include <functional>
#include <optional>

namespace clip::app {

// The icons of the programs that entries came from, by the desktop entries that are installed now. Nothing of them is
// stored. One is looked up at a time, between the events of the window; until then, and if there is none, a neutral one
// is drawn.
class ProgramIcons : public QObject {
    Q_OBJECT
public:
    using Read = std::function<recorder::DesktopEntries()>; // called in another thread

    explicit ProgramIcons(Read read = [] { return recorder::DesktopEntries::read(); }, QObject* parent = nullptr);

    void draw(QPainter& painter, const QRectF& area, const Program& program, const QColor& neutral);
    QIcon iconOf(const Program& program, int size, qreal scale, const QColor& neutral);

    // Null until they have been read; prepare() begins it without waiting for the first icon.
    const recorder::DesktopEntries* entries() const { return m_entries ? &*m_entries : nullptr; }
    void prepare();

    // To be called when the window opens: what has been installed or removed since counts from then on.
    void refresh();

signals:
    void changed(); // at most every 50 ms
    void entriesRead();

private:
    struct Wanted {
        QString id;
        int size; // in pixels of the screen
        bool operator==(const Wanted&) const = default;
        friend size_t qHash(const Wanted& wanted, size_t seed) { return qHashMulti(seed, wanted.id, wanted.size); }
    };

    const QPixmap& picture(const Program& program, int size); // null if it is to be the neutral one
    void readEntries();
    void lookUpNext();
    void noteChange();

    const Read m_read;
    QFutureWatcher<recorder::DesktopEntries> m_reading;
    std::optional<recorder::DesktopEntries> m_entries;
    QString m_theme;
    QHash<Wanted, QPixmap> m_pictures; // also of those that are still to be looked up
    QList<Wanted> m_queue;
    QTimer m_next;
    QTimer m_tell;
};

// The icon of the program that an entry came from, beside its name. Not there for an unknown source.
class ProgramSymbol : public QWidget, public Themed {
    Q_OBJECT
public:
    ProgramSymbol(const QString& name, ProgramIcons& icons, double size, QWidget* parent = nullptr);

    // `meaning` is read aloud and is in the tool tip.
    void show(const std::optional<Program>& program, const QString& meaning);
    void setLook(const Look& look) override;

protected:
    void paintEvent(QPaintEvent*) override;

private:
    ProgramIcons& m_icons;
    const double m_size;
    std::optional<Program> m_program;
    Look m_look;
};

} // namespace clip::app
