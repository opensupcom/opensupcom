#include "picture/unit_details.hpp"

#include "picture/names.hpp"
#include "sim/command_names.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/weapon.hpp"

#include <algorithm>

namespace osc::picture {
namespace {

/// Where the order leads, as far as who watches may know.
void find_goal(const sim::SimState& sim, const sim::UnitCommand& cmd, i32 viewer, Order& out) {
    const auto lead_to = [&](const Vector3& place) {
        out.goal = Order::Goal::Place;
        out.place = place;
    };
    out.goal = Order::Goal::Nowhere;
    if (cmd.blip_lost || cmd.out_of_view || cmd.type == sim::CommandType::AssistCommander) return;
    if (!cmd.target_id) return lead_to(cmd.target_pos);
    if (const auto* blip = sim.recon_presentation_for(cmd.target_id, viewer))
        return lead_to(blip->last_known_position);
    const auto* target = sim.entity_registry().find(cmd.target_id);
    if (target && !target->destroyed() &&
        (viewer < 0 || target->army() == viewer || sim.is_ally(target->army(), viewer) ||
         sim.has_visual_intel(target, static_cast<u32>(viewer)))) {
        if (target->is_prop()) return lead_to(target->position()); // drawn where it stands
        out.goal = Order::Goal::Thing;
        out.thing = cmd.target_id;
        return;
    }
    if (target && target->is_unit() && !sim.interface_has(*target, viewer)) return; // aircraft give chase
    if (cmd.target_pos == Vector3{}) return;
    lead_to(cmd.target_pos);
}

void read(const sim::SimState& sim, const sim::Unit& unit, const sim::UnitCommand& cmd, i32 viewer,
          const Order* before, Names& names, Order& out) {
    out = {};
    out.id = cmd.made ? cmd.made : u64{1} << 63 | u64{unit.entity_id()} << 32 | (cmd.queue_serial & 0xffffffff);
    const auto known = sim::describe_command(cmd);
    out.name = known.command;
    out.number = known.number;
    find_goal(sim, cmd, viewer, out);
    // Points of a patrol, places to shoot at, and guarding (exe 0x0082c011).
    out.goes_round = cmd.type == sim::CommandType::Patrol || cmd.type == sim::CommandType::Guard ||
                     (cmd.type == sim::CommandType::Attack && !cmd.target_id && !cmd.blip);
    out.ferry = cmd.type == sim::CommandType::Ferry;
    if (cmd.type == sim::CommandType::BuildMobile && !cmd.blueprint_id.empty()) {
        out.building = names.keep(cmd.blueprint_id, before ? before->building : Name{});
        out.site = cmd.target_pos;
        // Not the height in the order: a script may have given any.
        if (sim.terrain()) out.site.y = sim.build_height(cmd.blueprint_id, out.site.x, out.site.z);
    }
}

} // namespace

std::shared_ptr<const Orders> orders_of(const sim::SimState& sim, const sim::Unit& unit, i32 viewer,
                                        const std::shared_ptr<const Orders>& before, Names& names, Orders& room) {
    const auto& queue = unit.command_queue();
    const auto& products = unit.factory_orders();
    if (queue.empty() && products.empty()) return nullptr;
    const auto fill = [&](const auto& from, std::vector<Order>& to, const std::vector<Order>* known) {
        to.resize(from.size());
        size_t i = 0;
        for (const auto& cmd : from) {
            read(sim, unit, cmd, viewer, known && i < known->size() ? &(*known)[i] : nullptr, names, to[i]);
            ++i;
        }
    };
    room.shown = !unit.has_category("INSIGNIFICANTUNIT");
    room.building = unit.is_building();
    fill(queue, room.queue, before ? &before->queue : nullptr);
    room.of_products.clear();
    if (!products.empty() && unit.has_category("FACTORY") && !unit.has_category("MOBILE"))
        fill(products, room.of_products, before ? &before->of_products : nullptr);
    return before && *before == room ? before : std::make_shared<const Orders>(room);
}

std::shared_ptr<const Ranges> ranges_of(const sim::Unit& unit, const std::shared_ptr<const Ranges>& before) {
    const auto& weapons = unit.weapons();
    // A switch that the unit does not have cannot be off.
    const auto off = [&](const char* cap, i32 bit) { return unit.get_script_bit(bit) && unit.has_toggle_cap(cap); };
    const bool jamming = off("RULEUTC_JammingToggle", 2), stealth = off("RULEUTC_StealthToggle", 5),
               intel = off("RULEUTC_IntelToggle", 3);
    if (before && before->intel_revision == unit.intel_revision() && before->jamming_off == jamming &&
        before->stealth_off == stealth && before->intel_off == intel &&
        std::equal(weapons.begin(), weapons.end(), before->weapons.begin(), before->weapons.end(),
                   [](const auto& weapon, const auto& was) {
                       return weapon->min_range == was[0] && weapon->max_range == was[1];
                   }))
        return before;
    auto made = std::make_shared<Ranges>();
    for (const auto& weapon : weapons) made->weapons.push_back({weapon->min_range, weapon->max_range});
    const auto radius = [&](const char* type) {
        const auto& states = unit.intel_states();
        const auto at = states.find(type);
        return at == states.end() ? 0.0f : at->second.radius;
    };
    made->radar = radius("Radar");
    made->sonar = radius("Sonar");
    made->omni = radius("Omni");
    made->stealth = std::max({radius("RadarStealthField"), radius("SonarStealthField"), radius("CloakField")});
    made->jamming_off = jamming;
    made->stealth_off = stealth;
    made->intel_off = intel;
    made->intel_revision = unit.intel_revision();
    return made;
}

} // namespace osc::picture
