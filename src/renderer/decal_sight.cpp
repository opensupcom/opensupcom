#include "renderer/decal_sight.hpp"

#include "map/decal_geometry.hpp"
#include "map/terrain.hpp"
#include "map/visibility_grid.hpp"
#include "sim/army_brain.hpp"
#include "sim/ieffect.hpp"
#include "sim/sim_state.hpp"

#include <algorithm>
#include <cmath>

namespace osc::renderer {

namespace {

constexpr u32 kSplatTicks = 10; // 0x00780ec6: add eax, 0xa
constexpr u32 kEverybody = ~0u;

u32 army_total(const sim::SimState& sim) {
    return static_cast<u32>(std::min<size_t>(
        sim.army_count(), map::VisibilityGrid::MAX_ARMIES));
}

/// Scripts count armies from one and say -1 for none.
i32 owner_of(const sim::SimState& sim, const sim::IEffect& decal) {
    const i32 owner = decal.army() - 1;
    return owner >= 0 && owner < static_cast<i32>(sim.army_count()) ? owner
                                                                    : -1;
}

bool allied(const sim::SimState& sim, i32 army, i32 with) {
    return army == with || sim.is_ally(army, with);
}

bool sees(const sim::SimState& sim, const sim::IEffect& decal, u32 army) {
    const auto* grid = sim.visibility_grid();
    const auto* terrain = sim.terrain();
    if (!grid || !terrain) return true;
    const auto area = map::decal_footprint_bounds(
        terrain->heightmap(),
        map::runtime_decal_footprint(
            decal.offset_x(), decal.offset_y(), decal.offset_z(),
            static_cast<f32>(decal.get_param("ROTATION")),
            static_cast<f32>(decal.get_param("WIDTH")),
            static_cast<f32>(decal.get_param("HEIGHT"))));
    const bool underwater =
        terrain->has_water() && decal.offset_y() < terrain->water_elevation();
    // Cells floor(min / size) up to, not including, ceil(max / size) (exe 0x005c4b50), of the
    // vision grid above water and the water grid below.
    const i32 cell = underwater ? map::VisibilityGrid::CELL_SIZE
                                : map::VisibilityGrid::FOG_CELL_SIZE;
    for (i32 z = area.min_z / cell * cell; z < area.max_z; z += cell)
        for (i32 x = area.min_x / cell * cell; x < area.max_x; x += cell)
            if (grid->has_layer_vision(static_cast<f32>(x), static_cast<f32>(z),
                                       army, underwater))
                return true;
    return false;
}

} // namespace

void DecalSight::clear() {
    found_.clear();
    started_ = false;
}

void DecalSight::find(const sim::SimState& sim, Found& found, u32 army) {
    found.armies |= 1u << army;
    for (u32 other = 0; other < army_total(sim); ++other)
        if (allied(sim, static_cast<i32>(other), static_cast<i32>(army)))
            found.armies |= 1u << other;
}

bool DecalSight::may_find(const sim::SimState& sim, const sim::IEffect& decal,
                          u32 army, u32 tick) {
    if (decal.type() == sim::EffectType::SPLAT) {
        if (decal.birth_time() < 0) return false; // made to last for ever
        const auto made = static_cast<u32>(std::lround(decal.birth_time() * 10));
        if (made + kSplatTicks <= tick) return false;
    }
    const i32 owner = owner_of(sim, decal);
    return owner < 0 || allied(sim, owner, static_cast<i32>(army)) ||
           sees(sim, decal, army);
}

void DecalSight::update(const sim::SimState& sim) {
    const u32 armies = army_total(sim);
    const u32 now = sim.tick_count();
    if (!started_ || now < tick_) tick_ = now;
    started_ = true;
    // After a jump the world of the skipped ticks is gone. Looking again with today's eyes
    // helps nobody beyond every army's turn once and the splats'.
    const u32 first = std::max(tick_ + 1, now - std::min(now, armies + kSplatTicks));

    next_.clear();
    size_t old = 0;
    for (const auto& fx : sim.effect_registry().all()) {
        if (!fx || fx->destroyed()) continue;
        const bool splat = fx->type() == sim::EffectType::SPLAT;
        if (!splat && fx->type() != sim::EffectType::DECAL) continue;
        while (old < found_.size() && found_[old].id < fx->id()) ++old;

        Found entry{fx->id(), 0};
        if (old < found_.size() && found_[old].id == fx->id()) {
            entry = found_[old];
        } else if (const i32 owner = owner_of(sim, *fx);
                   owner < 0 || sim.fog_mode() == sim::FogMode::None) {
            entry.armies = kEverybody;
        } else {
            for (u32 army = 0; army < armies; ++army) {
                if (splat) {
                    if (allied(sim, owner, static_cast<i32>(army)))
                        entry.armies |= 1u << army;
                } else if (!sim.army_at(army)->is_out_of_game() &&
                           may_find(sim, *fx, army, now)) {
                    find(sim, entry, army);
                }
            }
        }
        for (u32 tick = first; armies > 0 && tick <= now; ++tick) {
            const u32 army = tick % armies;
            if ((entry.armies >> army & 1u) == 0 &&
                !sim.army_at(army)->is_out_of_game() &&
                may_find(sim, *fx, army, tick))
                find(sim, entry, army);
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

} // namespace osc::renderer
