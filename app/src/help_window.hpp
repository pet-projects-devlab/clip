#pragma once

#include "controls.hpp"
#include "help_text.hpp"

#include <QListWidget>
#include <QWidget>

#include <memory>

class QTextDocument;

namespace clip::app {

class HelpView;

// The parts of the help below the names of their groups, which cannot be chosen.
class HelpList : public QListWidget, public Themed {
    Q_OBJECT
public:
    explicit HelpList(QWidget* parent = nullptr);
    void show(const QList<HelpPart>& parts);
    void choose(const QString& id); // without a signal; nothing if it is not there
    QString chosen() const;

    void setLook(const Look& look) override;
    QModelIndex moveCursor(CursorAction action, Qt::KeyboardModifiers modifiers) override;
    void scrollTo(const QModelIndex& index, ScrollHint hint = EnsureVisible) override;

signals:
    void chosenByUser(const QString& id);
};

// The help: a list of its parts at the side, and one part.
class HelpWindow : public QWidget {
    Q_OBJECT
public:
    // What the source names must live longer.
    HelpWindow(const HelpFacts& facts, AppearanceSource& scheme, const Wording& wording);
    ~HelpWindow() override;

    void showPart(const QString& id); // from its beginning

signals:
    void closed();

protected:
    void closeEvent(QCloseEvent* event) override;
    void showEvent(QShowEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void choose(); // what applies
    void draw(); // the part
    void updateLook();
    void updateWords();
    bool handleKey(const QKeyEvent& event);

    HelpFacts m_facts;
    AppearanceSource& m_scheme;
    const Wording m_wording;
    Look m_look;
    QList<HelpPart> m_parts; // that are shown
    QString m_part;
    HelpList* m_list;
    HelpView* m_text;
    std::unique_ptr<QTextDocument> m_document;
};

} // namespace clip::app
