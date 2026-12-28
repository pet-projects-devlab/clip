#pragma once

#include "paste.hpp"

namespace clip::test {

// Stands for the desktop where a test plays the program below and what becomes of the keys.
class PlayedPasteDesktop : public app::PasteDesktop {
public:
    static app::Target target(const QString& name = QStringLiteral("Редактор"))
    {
        return {"window of " + name.toUtf8(), QStringLiteral("org.example.editor"), {}, name, 42};
    }

    Access where = Access::Ready;
    std::optional<app::Target> below;  // the active window
    std::optional<app::Target> before; // the one used before Clip's
    app::Sent::Result result = app::Sent::Result::Done;
    QStringList sent; // the names of the targets that have got keys
    int activated = 0;
    bool areKeysUp = true;
    std::function<void()> beforeActive; // happens while the desktop is asked for the active window

    void tellChange() { emit changed(); }

    Access access() const override { return where; }
    std::optional<app::Target> active() const override { return where == Access::Ready ? below : std::nullopt; }
    void askActive(std::function<void(std::optional<app::Target>)> answer) override
    {
        if (!beforeActive) {
            answer(active());
            return;
        }
        QMetaObject::invokeMethod(this, [this, answer = std::move(answer)] {
            if (beforeActive)
                std::exchange(beforeActive, {})();
            answer(active());
        }, Qt::QueuedConnection);
    }
    std::optional<app::Target> lastUsed() const override { return where == Access::Ready ? before : std::nullopt; }
    void activate(const app::Target&) override { ++activated; }
    void askReleased(std::function<void(bool)> answer) override
    {
        QMetaObject::invokeMethod(this, [this, answer = std::move(answer)] { answer(areKeysUp); }, Qt::QueuedConnection);
    }
    void send(const app::Target& target, app::PasteKeys, QDeadlineTimer, std::function<void(app::Sent)> done) override
    {
        if (result == app::Sent::Result::Done)
            sent << target.name;
        QMetaObject::invokeMethod(this, [this, done = std::move(done)] { done({result, app::monotonicNow()}); }, Qt::QueuedConnection);
    }
    void cancel() override {}
};

// Declared before the windows, because they use it.
struct PlayedPaste {
    PlayedPasteDesktop desktop;
    app::Paste paste{desktop, {.limitMs = 300, .againMs = 10}};
};

} // namespace clip::test
