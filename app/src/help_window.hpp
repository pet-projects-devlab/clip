#pragma once

#include "controls.hpp"
#include "help_text.hpp"

#include <QListWidget>
#include <QWidget>

#include <memory>

class QLineEdit;
class QTextDocument;

namespace clip::app {

class HelpView;
struct HelpPlace;

// The parts of the help below the names of their groups, which cannot be chosen.
class HelpList : public QListWidget, public Themed {
    Q_OBJECT
public:
    explicit HelpList(QWidget* parent = nullptr);
    void setParts(const QList<HelpPart>& parts);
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
    void setFacts(const HelpFacts& facts); // what one reads stays where it is

signals:
    void closed();

protected:
    void closeEvent(QCloseEvent* event) override;
    void showEvent(QShowEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    QWidget* buildSide();
    // What applies and has the words. The part that is shown stays, if it is still there and no other one is wanted.
    void choose(bool isSearchNew = false);
    void chooseAt(const HelpPlace& place, bool isSearchNew = false); // of the part that is shown
    void draw(const HelpPart& part);
    void updateLook();
    void updateWords();
    bool handleKey(const QKeyEvent& event, const QObject* origin);

    HelpFacts m_facts;
    AppearanceSource& m_scheme;
    const Wording m_wording;
    Look m_look;
    QList<HelpPart> m_parts; // in the list
    QString m_part; // the one being read; kept while nothing is found
    QLineEdit* m_search;
    HelpList* m_list;
    Label* m_allLabel;
    Switch* m_all;
    HelpView* m_text;
    std::unique_ptr<QTextDocument> m_document;
};

} // namespace clip::app
