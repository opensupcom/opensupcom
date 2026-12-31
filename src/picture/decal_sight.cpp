#include "picture/decal_sight.hpp"

#include "map/decal_geometry.hpp"
#include "map/terrain.hpp"
#include "map/visibility_grid.hpp"
#include "picture/effects.hpp"
#include "sim/army_brain.hpp"
#include "sim/sim_state.hpp"

#include <algorithm>
#include <cmath>

namespace osc::picture {

namespace {

constexpr u32 kSplatTicks = 10; // 0x00780ec6: add eax, 0xa
constexpr u32 kEverybody = ~0u;

} // namespace

void DecalSight::clear() {
    found_.clear();
    told_ = nullptr;
    started_ = false;
}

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

bool DecalSight::may_find(const sim::SimState& sim, const Found& found, u32 army, u32 tick) const {
    const Effect& decal = *found.as;
    if (decal.what == Effect::What::Splat && (!decal.made || *decal.made + kSplatTicks <= tick))
        return false; // one that lasts for ever is not found at all
    if (decal.army < 0 || decal.army >= static_cast<i32>(count_)) return true; // nobody's
    if (friends_[static_cast<size_t>(decal.army)] >> army & 1u) return true;
    const auto* grid = sim.visibility_grid();
    if (!grid || !sim.terrain()) return true;
    const auto& area = found.area;
    return grid->has_layer_vision_in(area.min_x, area.min_z, area.max_x, area.max_z, army, found.underwater);
}

void DecalSight::update(const sim::SimState& sim, const Effects& effects) {
    look_at_armies(sim);
    const u32 now = sim.tick_count();
    if (!started_ || now < tick_) tick_ = now;
    started_ = true;
    // After a jump the world of the skipped ticks is gone. Looking again with today's eyes
    // helps nobody beyond every army's turn once and the splats'.
    const u32 first = std::max(tick_ + 1, now - std::min(now, count_ + kSplatTicks));
    const auto* terrain = sim.terrain();

    next_.clear();
    size_t old = 0;
    for (const auto& piece : effects.pieces) for (const auto& fx : piece->marks) {
        while (old < found_.size() && found_[old].id < fx->id) ++old;
        const bool known = old < found_.size() && found_[old].id == fx->id;
        Found entry = known ? found_[old] : Found{.id = fx->id};
        if (entry.as != fx.get() && terrain) {
            entry.area = map::decal_footprint_bounds(
                terrain->heightmap(), map::runtime_decal_footprint(fx->offset.x, fx->offset.y, fx->offset.z,
                                                                   fx->turn, fx->width, fx->depth));
            entry.underwater = terrain->has_water() && fx->offset.y < terrain->water_elevation();
        }
        entry.as = fx.get();
        if (!known) {
            const bool nobodys = fx->army < 0 || fx->army >= static_cast<i32>(count_);
            if (nobodys || sim.fog_mode() == sim::FogMode::None) {
                entry.armies = kEverybody;
            } else if (fx->what == Effect::What::Splat) {
                entry.armies = friends_[static_cast<size_t>(fx->army)];
            } else {
                for (u32 army = 0; army < count_; ++army)
                    if ((playing_ >> army & 1u) && may_find(sim, entry, army, now)) find(entry, army);
            }
        }
        for (u32 tick = first; count_ > 0 && tick <= now; ++tick) {
            const u32 army = tick % count_;
            if ((entry.armies >> army & 1u) == 0 && (playing_ >> army & 1u) && may_find(sim, entry, army, tick))
                find(entry, army);
        }
        next_.push_back(entry);
    }
    found_.swap(next_);
    tick_ = now;
}

bool DecalSight::shown(u32 id, i32 army) const {
    if (!map::has_fog(army)) return true;
    if (army >= 32) return false;
    const auto at = std::lower_bound(
        found_.begin(), found_.end(), id,
        [](const Found& found, u32 wanted) { return found.id < wanted; });
    return at != found_.end() && at->id == id && (at->armies >> army & 1u);
}

std::shared_ptr<const std::vector<u32>> DecalSight::found_by(i32 army) {
    telling_.clear();
    if (army >= 0 && army < 32)
        for (const auto& found : found_)
            if (found.armies >> army & 1u) telling_.push_back(found.id);
    if (!told_ || *told_ != telling_) told_ = std::make_shared<const std::vector<u32>>(telling_);
    return told_;
}

} // namespace osc::picture
