#include "sim/sync_parts.hpp"

#include "core/maths.h"
#include "sim/army_brain.hpp"
#include "sim/economy_event.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/weapon.hpp"

namespace osc::sim {
namespace {

class Checksum { // FNV-1a
public:
    void number(u64 v) { h_ = (h_ ^ v) * 1099511628211ULL; }
    void signed_number(i32 v) { number(static_cast<u32>(v)); }
    void real(f32 v) { number(maths::bits(v)); }
    void real(f64 v) { number(maths::bits(v)); }
    void place(const Vector3& v) { real(v.x), real(v.y), real(v.z); }
    u32 value() const { return static_cast<u32>(h_ ^ (h_ >> 32)); }

private:
    u64 h_ = 1469598103934665603ULL;
};

void add_orders(Checksum& orders, const Unit& unit) {
    if (unit.command_queue().empty()) return;
    orders.number(unit.entity_id());
    for (const UnitCommand& order : unit.command_queue()) {
        orders.number(static_cast<u64>(order.type));
        orders.place(order.target_pos);
        orders.number(order.target_id);
        orders.number(order.command_id);
    }
}

void add_weapons(Checksum& weapons, const Unit& unit) {
    if (unit.weapons().empty()) return;
    weapons.number(unit.entity_id());
    for (const auto& weapon : unit.weapons()) {
        weapons.number(weapon->enabled);
        weapons.number(weapon->target_entity_id);
        if (weapon->target_ground) weapons.place(weapon->target_ground_position);
        weapons.signed_number(weapon->fire_cooldown_ticks);
        weapons.signed_number(weapon->target_check_countdown);
    }
}

} // namespace

u32 SyncParts::together() const {
    Checksum all;
    for (size_t part = 0; part < Count; ++part)
        if (part != Scripts) all.number(of[part]);
    return all.value();
}

SyncParts SimState::compute_sync_parts() const {
    std::array<Checksum, SyncParts::Count> sums;

    auto& chance = sums[SyncParts::Chance];
    chance.number(tick_count_);
    chance.number(sim_random_.draws());
    chance.number(entity_registry_.next_entity_id());
    chance.number(next_command_id_);

    auto& economy = sums[SyncParts::Economy];
    for (const auto& army : armies_) {
        economy.number(static_cast<u64>(army->state()));
        for (const ResourceState* r : {&army->economy().mass, &army->economy().energy})
            for (const f64 v : {r->stored, r->income, r->requested, r->max_storage}) economy.real(v);
    }
    for (const auto& [id, event] : economy_events_) {
        economy.number(id);
        economy.signed_number(event->ticks_left());
    }

    auto& units = sums[SyncParts::Units];
    for (const u32 id : entity_registry_.ordered_ids()) {
        const Entity* e = entity_registry_.find(id);
        if (!e) continue;
        units.number(id);
        units.signed_number(e->army());
        units.number(e->destroyed());
        units.place(e->position());
        units.real(e->health());
        if (!e->is_unit()) continue;
        add_orders(sums[SyncParts::Orders], static_cast<const Unit&>(*e));
        add_weapons(sums[SyncParts::Weapons], static_cast<const Unit&>(*e));
    }

    auto& scripts = sums[SyncParts::Scripts];
    thread_manager_.for_each_thread([&](i32 wakes, u32 resumes) {
        scripts.signed_number(wakes);
        scripts.number(resumes);
    });

    SyncParts parts;
    for (size_t part = 0; part < SyncParts::Count; ++part) parts.of[part] = sums[part].value();
    return parts;
}

u32 SimState::compute_sync_checksum() const { return compute_sync_parts().together(); }

} // namespace osc::sim
