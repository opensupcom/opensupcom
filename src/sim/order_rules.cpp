#include "sim/order_rules.hpp"

#include "sim/command_names.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

namespace osc::sim {
namespace {

bool names_a_target(CommandType type) {
    switch (type) {
    case CommandType::Stop:
    case CommandType::BuildFactory:
    case CommandType::Upgrade:
    case CommandType::Script:
    case CommandType::Dive:
    case CommandType::Pause:
    case CommandType::Enhance:
    case CommandType::BuildSiloNuke:
    case CommandType::BuildSiloTactical:
    case CommandType::AssistCommander:
    case CommandType::KillSelf:
    case CommandType::DestroySelf:
        return false;
    default:
        return true;
    }
}

bool guards(const Unit& unit, u32 id) {
    const auto& orders = unit.command_queue();
    return !orders.empty() && orders.front().type == CommandType::Guard &&
           orders.front().target_id == id;
}

} // namespace

bool accepts_order(const SimState& sim, const Unit& unit, const UnitCommand& order,
                   bool clear_existing) {
    if (unit.is_killed()) return false; // 0x006f58c0 asks for nothing else
    if (!unit.old_enough_for_orders()) return false;

    const Entity* target =
        order.target_id ? sim.entity_registry().find(order.target_id) : nullptr;
    if (target && target->destroyed()) target = nullptr;
    const auto* target_unit =
        target && target->is_unit() ? static_cast<const Unit*>(target) : nullptr;

    if (names_a_target(order.type)) {
        const Vector3 at = target ? target->position() : order.target_pos;
        if (!sim.on_army_ground(unit.army(), at) || sim.beyond_no_rush(unit, at)) return false;
    }
    // Upgrading itself, it can only be told to stop, or what to do after
    // (0x006f6815: state 0x26, Enhancing).
    if (clear_existing && unit.is_enhancing() && order.type != CommandType::Stop)
        return false;

    const bool carried = unit.transport_id() != 0 && !unit.has_category("POD");
    const auto repairs = [&] {
        return target && !carried && unit.has_category("REPAIR") && target != &unit &&
               !sim.is_enemy(unit.army(), target->army());
    };
    switch (order.type) {
    case CommandType::Move:
    case CommandType::AggressiveMove:
    case CommandType::Patrol: {
        // An aircraft on a carrier's deck may be sent off; cargo may not.
        const auto* carrier = sim.entity_registry().find(unit.transport_id());
        if (carried && !(carrier && carrier->has_category("CARRIER"))) return false;
        return unit.is_mobile();
    }
    case CommandType::Dive:
        return unit.motion_type() == "RULEUMT_SurfacingSub";
    case CommandType::BuildFactory:
    case CommandType::BuildMobile:
        return unit.has_category("FACTORY") || unit.has_category("ENGINEER") ||
               unit.has_category("NEEDMOBILEBUILD") || unit.has_category("POD");
    case CommandType::Attack:
        if (!unit.is_mobile() && unit.weapon_count() == 0) return false;
        return !target || target->army() == unit.army() ||
               !sim.is_ally(unit.army(), target->army());
    case CommandType::Teleport:
        return unit.has_command_cap("RULEUCC_Teleport");
    case CommandType::Overcharge:
        return unit.has_command_cap("RULEUCC_Overcharge");
    case CommandType::Guard: {
        const auto* carrier = sim.entity_registry().find(unit.transport_id());
        if (carried && !(carrier && carrier->has_category("CARRIER"))) return false;
        if (!unit.has_command_cap("RULEUCC_Guard")) return false;
        if (!target_unit) return unit.is_mobile();
        return target_unit != &unit && !guards(*target_unit, unit.entity_id()) &&
               (!unit.has_category("FACTORY") || target_unit->has_category("FACTORY"));
    }
    case CommandType::Ferry:
        return unit.transport_id() == 0 && unit.has_category("TRANSPORTATION") &&
               unit.has_transport_controller();
    case CommandType::Reclaim:
        if (carried || !unit.has_category("RECLAIM")) return false;
        // Anything that is not finished (0x006f70f3), and else what is RECLAIMABLE.
        if (!target || (target_unit && target_unit->is_being_built())) return true;
        if (!target->has_category("RECLAIMABLE") || !target->reclaimable()) return false;
        return !target_unit || target_unit->layer() != "Air";
    case CommandType::Repair:
        return repairs();
    case CommandType::Sacrifice:
        return unit.has_command_cap("RULEUCC_Sacrifice") && repairs();
    case CommandType::Capture:
        if (carried || !unit.has_category("CAPTURE")) return false;
        if (!target) return true;
        return target_unit && target_unit->capturable() && !target_unit->is_killed() &&
               !target_unit->is_being_built() && target_unit->army() != unit.army() &&
               !sim.is_ally(unit.army(), target_unit->army());
    case CommandType::TransportLoad:
    case CommandType::TransportReverseLoad:
        // Who is aboard would wait for a lift that never comes once it is set down.
        return !unit.is_loaded();
    case CommandType::TransportUnload:
        return unit.layer() != "Seabed" &&
               (unit.has_transport_controller() || unit.transport_id() != 0);
    case CommandType::Upgrade: {
        const auto& orders = unit.command_queue();
        return orders.empty() || orders.back().type != CommandType::Upgrade ||
               orders.back().blueprint_id != order.blueprint_id;
    }
    default:
        return true;
    }
}

bool repeats_order(const SimState& sim, const std::vector<u32>& unit_ids,
                   const UnitCommand& order) {
    switch (order.type) {
    case CommandType::Move:
    case CommandType::AggressiveMove:
    case CommandType::Attack:
    case CommandType::Patrol:
    case CommandType::Reclaim:
    case CommandType::Repair:
    case CommandType::Capture:
    case CommandType::Sacrifice:
    case CommandType::TransportLoad:
        break;
    default:
        return false;
    }
    u32 last = 0;
    for (u32 id : unit_ids) {
        const auto* e = sim.entity_registry().find(id);
        if (!e || !e->is_unit()) return false;
        const auto& orders = static_cast<const Unit*>(e)->command_queue();
        if (orders.size() != 1) return false;
        const auto& now = orders.front();
        if (now.command_id == 0 ||
            describe_command(now).number != describe_command(order).number ||
            now.target_id != order.target_id || (last != 0 && now.command_id != last))
            return false;
        last = now.command_id;
        const f32 x = now.target_pos.x - order.target_pos.x,
                  y = now.target_pos.y - order.target_pos.y,
                  z = now.target_pos.z - order.target_pos.z;
        if (order.target_id == 0 && x * x + y * y + z * z >= 0.001f * 0.001f) return false;
    }
    if (last == 0) return false;
    // Nor did others get it with them, but for the transport they board.
    size_t doing = 0;
    const auto& registry = sim.entity_registry();
    for (u32 id : registry.ordered_unit_ids(registry.find(unit_ids.front())->army())) {
        const auto* e = registry.find(id);
        if (!e || e->destroyed() || id == order.target_id) continue;
        const auto& orders = static_cast<const Unit*>(e)->command_queue();
        doing += !orders.empty() && orders.front().command_id == last;
    }
    return doing == unit_ids.size();
}

bool aim_at_blip(const SimState& sim, i32 army, UnitCommand& order) {
    if (order.blip_lost) return false;
    const auto* blip = sim.get_blip_snapshot(order.blip, static_cast<u32>(army));
    const auto* at = sim.entity_registry().find(order.blip);
    const bool here = at && !at->destroyed();
    if (here && (!at->is_killed() || order.unseen)) {
        order.unseen = !blip;
        order.out_of_view |= order.unseen;
        if (order.unseen) order.target_pos = at->position();
        if (!at->is_killed()) return true;
    }
    // Nobody looked when it died, so nobody takes its blip away.
    if (order.unseen) {
        order.target_id = 0;
        return true;
    }
    // In sight, or mobile: once the unit is gone, the blip only waits for its army's
    // turn to look round.
    const bool remembered =
        blip && !blip->mobile && blip->presentation() != BlipSnapshot::Presentation::None;
    if (blip && here && !remembered) return true;
    order.target_id = 0;
    order.blip_lost = !remembered;
    if (order.blip_lost) return false;
    order.target_pos = blip->last_known_position;
    return true;
}

} // namespace osc::sim
