#include "gnome_desktop.hpp"
#include "hotkeys.hpp"

#include <QPointer>
#include <QTimer>

#include <array>

namespace clip::app {

namespace {

// The extension holds them, and only as long as it is connected.
class GnomeHotkeys : public Hotkeys {
public:
    GnomeHotkeys(GnomeDesktop& desktop, int againMs) : m_desktop(desktop)
    {
        m_again.setSingleShot(true);
        m_again.setInterval(againMs);
        connect(&m_again, &QTimer::timeout, this, &GnomeHotkeys::grab);
        connect(&desktop, &GnomeDesktop::connected, this, &GnomeHotkeys::begin);
        connect(&desktop, &GnomeDesktop::disconnected, this, [this] {
            ++m_question;
            m_again.stop();
            m_isUnanswered = false;
            set({}, {});
        });
        connect(&desktop, &GnomeDesktop::pressed, this, [this](const QString& word) {
            for (const Part& part : parts) {
                if (word == part.word)
                    emit pressed(part.function);
            }
        });
        if (desktop.isConnected())
            begin();
    }

    void askAgain() override
    {
        if (m_isUnanswered && m_desktop.isConnected())
            begin();
    }

    Kind kind() const override { return Kind::Gnome; }
    HotkeyState state(Function function) const override
    {
        switch (function) {
        case Function::Quick: return m_quick;
        case Function::History: return m_history;
        case Function::Pause: break;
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

    static constexpr int mostTries = 5;

    void begin()
    {
        m_again.stop();
        m_isUnanswered = true;
        m_tries = 0;
        grab();
    }

    // The extension gives back what it has before it grabs, so asking twice does no harm.
    void grab()
    {
        ++m_tries;
        QList<GnomeDesktop::Combination> combinations;
        for (const Part& part : parts)
            combinations << GnomeDesktop::Combination{part.word, part.keys};
        m_desktop.grab(combinations, [that = QPointer<GnomeHotkeys>(this), question = ++m_question](const std::optional<QStringList>& granted) {
            if (!that || question != that->m_question)
                return;
            if (!granted) {
                if (that->m_tries < mostTries)
                    that->m_again.start();
                return;
            }
            that->m_isUnanswered = false;
            const auto stateOf = [&](const Part& part) {
                const bool isGranted = granted->contains(part.word);
                const QKeySequence keys = defaultHotkey(part.function);
                return HotkeyState{.works = isGranted ? keys : QKeySequence(), .isTaken = !isGranted, .wanted = keys};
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
    bool m_isUnanswered = false;
    int m_tries = 0;
    QTimer m_again;
};

} // namespace

std::unique_ptr<Hotkeys> makeGnomeHotkeys(GnomeDesktop& desktop, int againMs)
{
    return std::make_unique<GnomeHotkeys>(desktop, againMs);
}

} // namespace clip::app
