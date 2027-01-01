#include "picture/decal_sight.hpp"

#include "map/decal_geometry.hpp"
#include "map/terrain.hpp"
#include "map/visibility_grid.hpp"
#include "picture/picture.hpp"
#include "sim/army_brain.hpp"
#include "sim/sim_state.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace osc::picture {

namespace {

constexpr u32 kSplatTicks = 10; // 0x00780ec6: add eax, 0xa
constexpr u32 kEverybody = ~0u;

} // namespace

void DecalSight::clear() { *this = {}; }

void DecalSight::look_at_armies(const sim::SimState& sim) {
    count_ = static_cast<u32>(std::min<size_t>(sim.army_count(), map::VisibilityGrid::MAX_ARMIES));
    friends_ = {};
    playing_ = 0;
    for (u32 army = 0; army < count_; ++army) {
        for (u32 other = 0; other < count_; ++other)
            if (army == other || sim.is_ally(static_cast<i32>(army), static_cast<i32>(other)))
                friends_[army] |= 1u << other;
        if (!sim.army_at(army)->is_out_of_game()) playing_ |= 1u << army;
    }
}

void DecalSight::find(Found& found, u32 army) const {
    found.armies |= 1u << army;
    for (u32 other = 0; other < count_; ++other)
        if (friends_[other] >> army & 1u) found.armies |= 1u << other;
}

/// So that it can be told again, and to whom it is worth telling.
void DecalSight::note(Piece& piece) {
    const u32 told = std::exchange(piece.told, 0);
    piece.wanted = 0;
    for (const Found& found : piece.found) {
        const Effect& mark = *found.mark;
        // Nobody finds a splat any more that is older, or that was made to last for ever.
        const bool in_time = mark.what != Effect::What::Splat || (mark.made && *mark.made + kSplatTicks > looks_from_);
        if (in_time) piece.wanted |= ~found.armies & playing_;
        if (told_to_ >= 0 && found.armies >> told_to_ & 1u) piece.told |= 1u << mark.id % Effects::PIECE;
    }
    told_is_old_ = told_is_old_ || piece.told != told;
}

bool DecalSight::may_find(const sim::SimState& sim, const Found& found, u32 army, u32 tick) const {
    const Effect& decal = *found.mark;
    if (decal.what == Effect::What::Splat && (!decal.made || *decal.made + kSplatTicks <= tick))
        return false; // one that lasts for ever is not found at all
    if (decal.army < 0 || decal.army >= static_cast<i32>(count_)) return true; // nobody's
    if (friends_[static_cast<size_t>(decal.army)] >> army & 1u) return true;
    const auto* grid = sim.visibility_grid();
    if (!grid || !sim.terrain()) return true;
    const auto& area = found.area;
    return grid->has_layer_vision_in(area.min_x, area.min_z, area.max_x, area.max_z, army, found.underwater);
}

/// The marks of the piece as they are now, with what is known of those that were there before.
void DecalSight::take_in(const sim::SimState& sim, Piece& piece, const std::shared_ptr<const Effects::Piece>& now) {
    const auto* terrain = sim.terrain();
    std::vector<Found> found;
    found.reserve(now->marks.size());
    size_t old = 0;
    for (const auto& mark : now->marks) {
        while (old < piece.found.size() && piece.found[old].mark->id < mark->id) ++old;
        const bool known = old < piece.found.size() && piece.found[old].mark->id == mark->id;
        Found entry = known ? piece.found[old] : Found{};
        if (entry.mark != mark.get() && terrain) {
            entry.area = map::decal_footprint_bounds(
                terrain->heightmap(), map::runtime_decal_footprint(mark->offset.x, mark->offset.y, mark->offset.z,
                                                                   mark->turn, mark->width, mark->depth));
            entry.underwater = terrain->has_water() && mark->offset.y < terrain->water_elevation();
        }
        entry.mark = mark.get();
        if (!known) {
            const bool nobodys = mark->army < 0 || mark->army >= static_cast<i32>(count_);
            if (nobodys || sim.fog_mode() == sim::FogMode::None) {
                entry.armies = kEverybody;
            } else if (mark->what == Effect::What::Splat) {
                entry.armies = friends_[static_cast<size_t>(mark->army)];
            } else {
                for (u32 army = 0; army < count_; ++army)
                    if ((playing_ >> army & 1u) && may_find(sim, entry, army, sim.tick_count())) find(entry, army);
            }
        }
        found.push_back(entry);
    }
    piece.found = std::move(found);
    piece.of = now; // the one before had the marks of the entries before
    note(piece);
}

void DecalSight::update(const sim::SimState& sim, const Effects& effects) {
    look_at_armies(sim);
    const u32 now = sim.tick_count();
    if (!started_ || now < tick_) tick_ = now;
    started_ = true;
    // After a jump the world of the skipped ticks is gone. Looking again with today's eyes
    // helps nobody beyond every army's turn once and the splats'.
    const u32 first = std::max(tick_ + 1, now - std::min(now, count_ + kSplatTicks));
    tick_ = now;
    looks_from_ = first;

    next_.clear();
    auto old = pieces_.begin();
    for (const auto& piece : effects.pieces) {
        for (; old != pieces_.end() && old->of->number < piece->number; ++old) told_is_old_ = true;
        const bool known = old != pieces_.end() && old->of->number == piece->number;
        if (piece->marks.empty()) continue;
        next_.push_back(known ? std::move(*old++) : Piece{});
        if (next_.back().of != piece) take_in(sim, next_.back(), piece);
    }
    told_is_old_ = told_is_old_ || old != pieces_.end();
    pieces_.swap(next_);

    for (u32 tick = first; count_ > 0 && tick <= now; ++tick) {
        const u32 army = tick % count_, bit = 1u << army;
        if ((playing_ & bit) == 0) continue;
        for (Piece& piece : pieces_) {
            if ((piece.wanted & bit) == 0) continue;
            for (Found& found : piece.found)
                if ((found.armies & bit) == 0 && may_find(sim, found, army, tick)) find(found, army);
            note(piece);
        }
    }
}

bool DecalSight::shown(u32 id, i32 army) const {
    if (!map::has_fog(army)) return true;
    if (army >= 32) return false;
    const auto at = std::lower_bound(pieces_.begin(), pieces_.end(), id / Effects::PIECE,
                                     [](const Piece& piece, u32 number) { return piece.of->number < number; });
    if (at == pieces_.end() || at->of->number != id / Effects::PIECE) return false;
    return std::any_of(at->found.begin(), at->found.end(), [&](const Found& found) {
        return found.mark->id == id && (found.armies >> army & 1u);
    });
}

std::shared_ptr<const std::vector<MarksFound>> DecalSight::found_by(i32 army) {
    if (army < 0 || army >= 32) army = -1;
    if (std::exchange(told_to_, army) != army)
        for (Piece& piece : pieces_) note(piece);
    if (!std::exchange(told_is_old_, false) && told_) return told_;
    auto now = std::make_shared<std::vector<MarksFound>>();
    now->reserve(pieces_.size());
    for (const Piece& piece : pieces_)
        if (piece.told != 0) now->push_back({piece.of->number, piece.told});
    if (!told_ || *told_ != *now) told_ = std::move(now);
    return told_;
}

} // namespace osc::picture
