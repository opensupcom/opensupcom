// What a drone and an engineering station do of themselves (CUnitPodAssist). Whatever is a POD
// or a STATIONASSISTPOD and has no orders is given the order AssistCommander at the end of its
// own tick. With auto mode on, a station and the drones of one look for work round themselves,
// and a commander's drones do what the commander does. Without work a drone hangs on whoever
// made it.
// Addresses are SupremeCommander.exe; FAF's program has the same code 0x6ac0 lower.

#include "lua/sim_bindings.hpp"
#include "map/terrain.hpp"
#include "sim/entity_registry.hpp"
#include "sim/bone_data.hpp"
#include "sim/sim_state.hpp"
#include "sim/surface_contact.hpp"
#include "sim/unit.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace osc::sim {
namespace {

const CategoryName kPod{"POD"}, kStationAssistPod{"STATIONASSISTPOD"}; // asked of every idle unit in every tick

constexpr i32 kProductionToggle = 4; // RULEUTC_ProductionToggle

Unit* live_unit(const EntityRegistry& registry, u32 id) {
    auto* e = id ? registry.find(id) : nullptr;
    return e && e->is_unit() && !e->destroyed() && !e->is_killed() ? static_cast<Unit*>(e) : nullptr;
}

f32 distance_squared(const Vector3& a, const Vector3& b) {
    const f32 x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
    return x * x + y * y + z * z;
}

/// How far a body is from a point, squared.
f32 gap_squared(const ContactBox& body, const Vector3& at) {
    const Vector3 d{at.x - body.center.x, at.y - body.center.y, at.z - body.center.z};
    f32 sum = 0;
    for (size_t i = 0; i < 3; ++i) {
        const Vector3& axis = body.axis[i];
        const f32 out = std::max(0.0f, std::abs(d.x * axis.x + d.y * axis.y + d.z * axis.z) - body.extent[i]);
        sum += out * out;
    }
    return sum;
}

} // namespace

/// The last thing of a unit's own tick (0x006afcaa to 0x006afdad; the mark 0x006ad3fc).
void Unit::help_of_itself(SimState& sim) {
    if (!command_queue_.empty() || destroyed() || is_killed() ||
        !(has_category(kPod) || has_category(kStationAssistPod)))
        return;
    UnitCommand order;
    order.type = CommandType::AssistCommander;
    sim.give_order(*this, order);
}

/// Sets out for the nearest thing to do round a station (0x006244d0): what is not finished,
/// what is damaged, and else what somebody there is busy with. Nothing that is moving.
bool Unit::find_station_work(SimContext& ctx) {
    if (!auto_mode_ || get_script_bit(kProductionToggle) || !ctx.sim) return false;
    const auto& registry = ctx.registry;
    const f32 reach = guard_scan_radius_;
    const Unit* best = nullptr;
    f32 nearest = std::numeric_limits<f32>::infinity();
    for (const u32 id : registry.collect_in_radius(position().x, position().z,
                                                   reach + registry.max_unit_collision_bound(),
                                                   EntityRegistry::Among::Units)) {
        const Unit* unit = live_unit(registry, id);
        if (!unit || unit == this || unit->has_moved() || unit->has_unit_state("BeingReclaimed") ||
            (unit->army() != army() && !ctx.sim->is_ally(unit->army(), army())) ||
            !ctx.sim->on_army_ground(army(), unit->position()) ||
            gap_squared(world_collision_box(*unit), position()) > reach * reach)
            continue;
        if (!unit->is_being_built() && unit->health() >= unit->max_health()) {
            if (const Unit* focus = live_unit(registry, unit->focus_entity_id())) unit = focus;
            else if (!unit->is_enhancing() && !unit->has_unit_state("SiloBuildingAmmo")) continue;
        }
        const f32 away = distance_squared(unit->position(), position());
        if (away >= nearest) continue;
        nearest = away;
        best = unit;
    }
    if (!best) return false;
    leave_home(ctx);
    set_out(best->has_unit_state("BeingReclaimed") ? CommandType::Reclaim : CommandType::Repair,
            best->entity_id());
    return true;
}

/// Sets out to help the commander with what it is doing (0x00624920).
bool Unit::find_commander_work(const Unit& commander, SimContext& ctx) {
    if (!auto_mode_) return false;
    const auto* focus = ctx.registry.find(commander.focus_entity_id());
    if (focus && focus->destroyed()) focus = nullptr;
    const auto* unit = focus && focus->is_unit() ? static_cast<const Unit*>(focus) : nullptr;
    CommandType work = CommandType::Repair;
    u32 target = 0;
    if (commander.is_enhancing())
        target = commander.entity_id();
    else if (unit && (unit->has_unit_state("SiloBuildingAmmo") || commander.is_repairing() ||
                      commander.in_building_state()))
        target = unit->entity_id();
    else if (focus && commander.is_reclaiming()) {
        work = CommandType::Reclaim;
        target = focus->entity_id();
    }
    if (target == 0) return false;
    leave_home(ctx);
    set_out(work, target);
    return true;
}

/// Lets go of whoever it hangs on, or gives up its place there (0x006242f0). A drone whose
/// maker is gone goes with it.
void Unit::leave_home(SimContext& ctx) {
    if (!is_mobile()) return;
    if (!live_unit(ctx.registry, creator_id_)) {
        // Asked before the script's own Kill: FAF's build bots are PODs without a maker, and
        // to the engine's Kill they are not to be killed (0x006aeb6a).
        if (script_says(ctx.L, "CheckCanBeKilled"))
            lua::kill_entity_through_lua(ctx.L, *this, nullptr, "");
        if (destroyed()) return;
    } else if (auto* home = live_unit(ctx.registry, pod_.home); !home) {
        pod_.home = creator_id_;
    } else if (transport_id_ == pod_.home) {
        home->detach_cargo(entity_id(), ctx.registry, ctx.L);
    } else {
        release_transport_reservation(ctx.registry);
    }
    navigator_.rise();
    pod_.step = PodAssist::Step::Begin;
}

/// One tick of the task (0x00624af0). False when it is over.
bool Unit::assist_commander(f64 dt, f32 efficiency, SimContext& ctx) {
    using Step = PodAssist::Step;
    const UnitCommand order = command_queue_.front();
    const u32 now = ctx.sim ? ctx.sim->tick_count() : 0;
    if (pod_.order != order.queue_serial) { // its constructor, 0x00623e80
        const auto* maker = live_unit(ctx.registry, creator_id_);
        pod_ = {};
        pod_.order = order.queue_serial;
        pod_.step = Step::Reserve;
        if (maker && maker->has_category("PODSTAGINGPLATFORM")) pod_.home = creator_id_;
        errand_ = {};
        errand_.order = order.queue_serial;
        set_unit_state("AssistingCommander", true);
    }
    // Its work is a task on top of this one, which does not run before that is over.
    if (errand_.target != 0 && (run_errand(dt, efficiency, ctx) || !is_current_order(order))) return true;

    const bool station = has_category(kStationAssistPod);
    while (now >= pod_.wake) {
        Unit* home = live_unit(ctx.registry, pod_.home);
        if (is_mobile() && !(home && home->has_transport_controller())) return false;
        if (command_queue_.size() > 1) return false; // 0x00624490
        if (!is_mobile()) {
            if (station) find_station_work(ctx);
            return true;
        }
        if (pod_.step != Step::Begin && (station ? find_station_work(ctx) : find_commander_work(*home, ctx)))
            return true;
        switch (pod_.step) { // 0x00624f68
        case Step::Begin:
            pod_.step = Step::Reserve;
            pod_.wake = now + 3;
            break;
        case Step::Reserve:
            if (!reserve_transport_slot(*home, ctx.registry)) {
                pod_.home = 0;
                return false;
            }
            pod_.step = Step::Approach;
            break;
        case Step::Approach: {
            // To where the place is, and where that will be in a second (0x00624dbe).
            const Vector3 place = entity_bone_world_position(*home, reserved_slot_.anchor);
            if (distance_squared(place, position()) < 0.5f * 0.5f || layer() == "Land") {
                pod_.step = Step::Attach;
                break;
            }
            const Vector3 way = home->tick_velocity();
            navigator_.land_at({place.x + way.x * 10, place.y + way.y * 10, place.z + way.z * 10},
                               entity_bone_world_axis(*home, reserved_slot_.anchor, 2), place.y);
            navigator_.update_air(*this, dt, ctx.terrain);
            return true;
        }
        case Step::Attach:
            navigator_.abort_move();
            attach_to_transport(home, ctx.registry, ctx.L);
            pod_.step = Step::Home;
            return true;
        case Step::Home:
            pod_.wake = now + 10;
            break;
        }
    }
    return true;
}

/// The task goes with its order, whoever took that away (0x00623fc0).
void Unit::settle_pod(SimContext& ctx) {
    if (pod_.order == 0 || (!command_queue_.empty() && command_queue_.front().queue_serial == pod_.order))
        return;
    leave_home(ctx);
    pod_ = {};
    set_unit_state("AssistingCommander", false);
}

} // namespace osc::sim
