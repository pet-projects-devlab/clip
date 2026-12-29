#pragma once

#include "helpers.hpp"
#include "hotkeys.hpp"

namespace clip::test {

// A desktop that gives combinations or not, as the test says.
class ChangeableHotkeys : public app::Hotkeys {
public:
    ChangeableHotkeys(const QKeySequence& quick, const QKeySequence& history) : has{{app::Function::Quick, quick}, {app::Function::History, history}} {}
    Kind kind() const override { return present; }
    app::HotkeyState state(app::Function function) const override
    {
        const QKeySequence keys = has.value(function);
        const app::Refused why = refused.value(function);
        if (why.isTaken)
            return {.isTaken = true, .owner = why.owner, .wanted = keys, .ownerFunction = why.ownerFunction, .holder = why.holder};
        return {.works = keys, .owner = shared.value(function), .wanted = keys};
    }
    QList<app::Function> functions() const override
    {
        QList<app::Function> all = Hotkeys::functions();
        if (present == Kind::Gnome)
            all.removeOne(app::Function::Plain);
        return all;
    }
    bool canBeSet() const override { return isPossible && Hotkeys::canBeSet(); }
    app::Refusals changeTo(const app::Combinations& wanted)
    {
        std::optional<app::Refusals> result;
        change(wanted, [&](const app::Refusals& refusals) { result = refusals; });
        REQUIRE(result);
        return *result;
    }

    Kind present = Kind::X11;
    bool isPossible = true;
    app::Combinations has;
    app::Refusals refused;                   // now
    QMap<app::Function, QString> shared;     // with these programs
    QMap<QKeySequence, app::Refused> denied; // what is not given, and why
    int applied = 0;
    std::optional<std::function<void()>> late; // set: the answers wait for the test

protected:
    void apply(const app::Combinations& whole, Answered answered) override
    {
        ++applied;
        has = whole;
        refused.clear();
        for (const auto& [function, keys] : whole.asKeyValueRange()) {
            if (denied.contains(keys))
                refused[function] = denied[keys];
        }
        if (late)
            late = [answered, refusals = refused] { answered(refusals); };
        else
            answered(refused);
    }
};

} // namespace clip::test
