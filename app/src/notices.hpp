#pragma once

#include "controls.hpp"
#include "wording.hpp"

#include <QTimer>

#include <functional>
#include <map>

namespace clip::app {

// Messages between the content and the status bar, at most one of each kind.
class Notices : public QWidget {
    Q_OBJECT
public:
    enum class Kind {
        SetAside, SettingsSetAside, HistoryLarge, DamageFound, RecorderGone, Extension, ExtensionOlder, ProgramsNameless, OtherQt, Updated, HotkeysReady,
        HotkeyTaken, PasteRefused, Unrecorded, CopiedTooOften, ReadFailed, ChangeFailed, UndoOffer, Copied, Saved, HotkeyHelp
    };

    struct Action {
        QString label;
        QString key;
        std::function<void()> run;
    };

    explicit Notices(const Wording& wording, QWidget* parent = nullptr);

    // Replaces the one of the same kind. It stays until it is hidden or dismissed, or for the given time.
    void show(Kind kind, const QString& message, int ms = 0, const Action& action = {});
    void hide(Kind kind);
    bool isShown(Kind kind) const;

signals:
    // By the user.
    void dismissed(clip::app::Notices::Kind kind);
    // A notice has gone that had the keyboard focus.
    void focusLost();

private:
    struct Row {
        QWidget* widget = nullptr;
        Label* message = nullptr;
        Button* button = nullptr;
        QTimer* timer = nullptr;
        std::function<void()> run;
    };
    void add(Kind kind, const QString& name, bool isWarning, bool canBeDismissed);

    const Wording m_wording;
    std::map<Kind, Row> m_rows;
};

} // namespace clip::app
