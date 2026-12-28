#include "paste_gnome.hpp"

namespace clip::app {

PasteGnome::PasteGnome(GnomeDesktop& desktop, Entries entries, const Timings& timings, Desktop ask)
    : m_desktop(desktop), m_entries(std::move(entries)), m_timings(timings), m_ask(std::move(ask))
{
}
PasteGnome::~PasteGnome() = default;

PasteDesktop::Access PasteGnome::access() const { return Access::None; }
std::optional<Target> PasteGnome::active() const { return std::nullopt; }
void PasteGnome::askActive(std::function<void(std::optional<Target>)> answer) { answer(std::nullopt); }
std::optional<Target> PasteGnome::lastUsed() const { return std::nullopt; }
void PasteGnome::askReleased(std::function<void(bool)> answer) { answer(false); }
void PasteGnome::send(const Target&, PasteKeys, QDeadlineTimer, std::function<void(Sent)> done) { done({}); }
void PasteGnome::cancel() {}
void PasteGnome::programsKnown() {}

} // namespace clip::app
