#include "gnome_desktop.hpp"
#include "hotkeys.hpp"

#include <QPointer>

#include <array>

namespace clip::app {

namespace {

// The extension holds them, and only as long as it is connected.
class GnomeHotkeys : public Hotkeys {
public:
    explicit GnomeHotkeys(GnomeDesktop& desktop) : m_desktop(desktop)
    {
        connect(&desktop, &GnomeDesktop::connected, this, [this] { grab(); });
        connect(&desktop, &GnomeDesktop::disconnected, this, [this] {
            ++m_question;
            set({}, {});
        });
        connect(&desktop, &GnomeDesktop::pressed, this, [this](const QString& word) {
            for (const Part& part : parts) {
                if (word == part.word)
                    emit pressed(part.function);
            }
        });
        if (desktop.isConnected())
            grab();
    }

    Kind kind() const override { return Kind::Gnome; }
    HotkeyState state(Function function) const override
    {
        switch (function) {
        case Function::Quick: return m_quick;
        case Function::History: return m_history;
        case Function::Plain: break; // GNOME lets no program without a window set the clipboard
        }
        return {};
    }

private:
    struct Part {
        Function function;
        QLatin1StringView word;
        QLatin1StringView keys;
    };
    static constexpr std::array parts{Part{Function::Quick, QLatin1StringView("quick"), QLatin1StringView("<Control><Alt>v")},
                                      Part{Function::History, QLatin1StringView("history"), QLatin1StringView("<Control><Alt>h")}};

    void grab()
    {
        QList<GnomeDesktop::Combination> combinations;
        for (const Part& part : parts)
            combinations << GnomeDesktop::Combination{part.word, part.keys};
        m_desktop.grab(combinations, [that = QPointer<GnomeHotkeys>(this), question = ++m_question](const std::optional<QStringList>& granted) {
            if (!that || question != that->m_question || !granted)
                return;
            const auto stateOf = [&](const Part& part) {
                const bool isGranted = granted->contains(part.word);
                return HotkeyState{isGranted ? defaultHotkey(part.function) : QKeySequence(), !isGranted, {}};
            };
            that->set(stateOf(parts[0]), stateOf(parts[1]));
        });
    }

    void set(const HotkeyState& quick, const HotkeyState& history)
    {
        if (quick == m_quick && history == m_history)
            return;
        m_quick = quick;
        m_history = history;
        emit changed();
    }

    GnomeDesktop& m_desktop;
    HotkeyState m_quick, m_history;
    int m_question = 0; // the last one
};

} // namespace

std::unique_ptr<Hotkeys> makeGnomeHotkeys(GnomeDesktop& desktop, [[maybe_unused]] int againMs)
{
    return std::make_unique<GnomeHotkeys>(desktop);
}

} // namespace clip::app
