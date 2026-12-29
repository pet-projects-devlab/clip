#include "gnome_desktop.hpp"
#include "hotkey_rules.hpp"
#include "hotkeys.hpp"
#include "settings.hpp"

#include <QPointer>
#include <QTimer>

#include <algorithm>
#include <array>
#include <utility>

namespace clip::app {

namespace {

// The extension holds them, and only as long as it is connected.
class GnomeHotkeys : public Hotkeys {
public:
    GnomeHotkeys(GnomeDesktop& desktop, Settings& settings, int againMs) : m_desktop(desktop), m_settings(settings)
    {
        for (Part& part : m_parts)
            part.state.wanted = settings.hotkey(part.function);
        m_again.setSingleShot(true);
        m_again.setInterval(againMs);
        connect(&m_again, &QTimer::timeout, this, &GnomeHotkeys::grab);
        connect(&desktop, &GnomeDesktop::connected, this, &GnomeHotkeys::begin);
        connect(&desktop, &GnomeDesktop::disconnected, this, [this] {
            ++m_question;
            m_again.stop();
            m_isUnanswered = false;
            show(std::nullopt);
        });
        connect(&desktop, &GnomeDesktop::pressed, this, [this](const QString& word) {
            for (const Part& part : m_parts) {
                if (word == part.word && !m_isResting) // a press may be on its way while they are given back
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
        const auto part = std::ranges::find(m_parts, function, &Part::function);
        return part == m_parts.end() ? HotkeyState() : part->state;
    }
    // GNOME lets no program without a window set the clipboard, so none for pasting without formatting.
    QList<Function> functions() const override { return {Function::Quick, Function::History, Function::Pause}; }
    bool canBeSet() const override { return m_canBeSet; }

    void rest(bool isResting) override
    {
        m_isResting = isResting;
        if (m_isApplying || !m_desktop.isConnected())
            return; // the end of the change sees to it, or the next connection
        if (isResting) {
            m_again.stop();
            giveBack();
        } else {
            begin();
        }
    }

protected:
    void apply(const Combinations& whole, Answered answered) override
    {
        for (Part& part : m_parts)
            part.state.wanted = whole.value(part.function);
        m_again.stop();
        m_isApplying = true;
        ask([this, answered = std::move(answered)](bool isAnswered) {
            m_isApplying = false;
            Refusals refused;
            for (const Part& part : m_parts) {
                if (!isAnswered || part.state.isTaken)
                    refused[part.function] = {.isTaken = isAnswered, .holder = part.state.holder};
            }
            if (m_desktop.isConnected() && m_isResting) {
                giveBack();
            } else if (m_desktop.isConnected() && !isAnswered) {
                m_isUnanswered = true;
                m_tries = 0;
                m_again.start();
            }
            answered(refused);
        });
    }
    void keep(const Combinations& got) override { m_settings.setHotkeys(got); }

private:
    struct Part {
        Function function;
        QString word; // comes back with a press
        HotkeyState state = {};
    };

    static constexpr int mostTries = 5;

    void begin()
    {
        if (m_isResting || m_isApplying)
            return;
        m_again.stop();
        m_isUnanswered = true;
        m_tries = 0;
        grab();
    }

    void grab()
    {
        ++m_tries;
        ask([this, question = m_question + 1](bool isAnswered) {
            if (!isAnswered && question == m_question && m_tries < mostTries)
                m_again.start();
        });
    }

    // The function that has the same combination and stands before this one.
    std::optional<Function> holderOf(const Part& part) const
    {
        const auto first = std::ranges::find(m_parts, part.state.wanted, [](const Part& one) { return one.state.wanted; });
        return &*first == &part ? std::nullopt : std::optional(first->function);
    }

    // The extension gives back what it has before it grabs, so asking twice does no harm. Not answered: also if something else has been asked since.
    void ask(std::function<void(bool isAnswered)> then)
    {
        QList<GnomeDesktop::Combination> combinations;
        for (const Part& part : m_parts) {
            if (!part.state.wanted.isEmpty() && !holderOf(part))
                combinations << GnomeDesktop::Combination{part.word, acceleratorOf(part.state.wanted)};
        }
        m_desktop.grab(combinations, [that = QPointer<GnomeHotkeys>(this), question = ++m_question, then = std::move(then)](const std::optional<QStringList>& granted) {
            if (!that)
                return;
            const bool isAnswered = granted && question == that->m_question;
            if (isAnswered) {
                that->m_isUnanswered = false;
                that->show(granted);
            }
            then(isAnswered);
        });
    }

    void giveBack()
    {
        ++m_question; // what is still asked for does not count
        m_desktop.grab({}, [](const std::optional<QStringList>&) {});
    }

    // What the extension has granted; nothing: it is not there.
    void show(const std::optional<QStringList>& granted)
    {
        bool isChanged = std::exchange(m_canBeSet, granted.has_value()) != granted.has_value();
        for (Part& part : m_parts) {
            const QKeySequence wanted = part.state.wanted;
            HotkeyState now{.wanted = wanted};
            if (granted && !wanted.isEmpty()) {
                now.isTaken = !granted->contains(part.word);
                now.works = now.isTaken ? QKeySequence() : wanted;
                now.holder = holderOf(part);
            }
            isChanged = isChanged || now != part.state;
            part.state = now;
        }
        if (isChanged && !m_isApplying) // the end of a change tells by itself
            emit changed();
    }

    GnomeDesktop& m_desktop;
    Settings& m_settings;
    std::array<Part, 3> m_parts{Part{Function::Quick, QStringLiteral("quick")}, Part{Function::History, QStringLiteral("history")},
                                Part{Function::Pause, QStringLiteral("pause")}};
    int m_question = 0; // the last one
    bool m_canBeSet = false; // as soon as the extension has answered
    bool m_isUnanswered = false;
    bool m_isResting = false;
    bool m_isApplying = false;
    int m_tries = 0;
    QTimer m_again;
};

} // namespace

std::unique_ptr<Hotkeys> makeGnomeHotkeys(GnomeDesktop& desktop, Settings& settings, int againMs)
{
    return std::make_unique<GnomeHotkeys>(desktop, settings, againMs);
}

} // namespace clip::app
