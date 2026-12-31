#include "renderer/build_squares.hpp"

#include "ui/command_mode.hpp"

#include <cmath>
#include <map>
#include <unordered_map>

namespace osc::renderer {

std::vector<OrderedSite> ordered_sites(const sim::SimState& sim, i32 army) {
    std::vector<OrderedSite> out;
    std::unordered_map<u64, size_t> known;
    const auto& units = sim.entity_registry();
    for (const u32 id : units.ordered_unit_ids()) {
        const auto* e = units.find(id);
        if (!e || !e->is_unit() || e->destroyed() || e->is_killed() ||
            (army >= 0 && e->army() != army))
            continue;
        const auto& unit = static_cast<const sim::Unit&>(*e);
        const auto& queue = unit.command_queue();
        for (size_t i = 0; i < queue.size(); ++i) {
            const auto& order = queue[i];
            if (order.type != sim::CommandType::BuildMobile || order.blueprint_id.empty()) continue;
            // An order without a number is its unit's alone.
            const auto [at, first] = order.made ? known.try_emplace(order.made, out.size())
                                                : std::pair{known.end(), true};
            if (first) {
                // Not the height in the order: a script may have given any.
                auto place = order.target_pos;
                if (sim.terrain()) place.y = sim.build_height(order.blueprint_id, place.x, place.z);
                out.push_back({order.made, order.blueprint_id, place});
            }
            // The builder's first order, and there is something to build (exe 0x008591a0).
            if (i == 0 && unit.is_building())
                out[at == known.end() ? out.size() - 1 : at->second].begun = true;
        }
    }
    return out;
}

bool side_by_side(const sim::GroundRect& a, const sim::GroundRect& b) {
    const auto meet = [](f32 a0, f32 a1, f32 b0, f32 b1) {
        return std::abs(a0 - b1) < 1 || std::abs(a1 - b0) < 1;
    };
    const auto along = [](f32 a0, f32 a1, f32 b0, f32 b1) {
        return (a0 >= b0 && a1 <= b1) || (b0 >= a0 && b1 <= a1);
    };
    if (meet(a.x0, a.x1, b.x0, b.x1)) return along(a.z0, a.z1, b.z0, b.z1);
    return meet(a.z0, a.z1, b.z0, b.z1) && along(a.x0, a.x1, b.x0, b.x1);
}

std::vector<BuildSquare> build_squares(lua_State* L, const sim::SimState& sim,
                                       const SquaresShown& shown) {
    std::vector<BuildSquare> out;
    std::map<std::string, sim::Skirt> skirts;
    const auto room = [&](const std::string& blueprint, const sim::Vector3& at) {
        const auto [found, first] = skirts.try_emplace(blueprint);
        if (first) found->second = sim::read_skirt(L, blueprint);
        return found->second.at(at.x, at.z);
    };

    if (const auto* sites = shown.ordered) {
        const auto* drag = shown.dragged;
        for (const auto& site : *sites) {
            if (!drag || drag->order == 0 || drag->order != site.order) continue;
            const auto at = drag->moved ? sim::Vector3{drag->x, drag->y, drag->z} : site.at;
            out.push_back({room(site.blueprint, at), at, true,
                           drag->allowed ? BuildSquare::FREE : BuildSquare::REFUSED});
        }
        for (const auto& site : *sites)
            out.push_back({room(site.blueprint, site.at), site.at, false, BuildSquare::ORDERED});
    }
    if (!shown.planned) return out;

    std::vector<BuildSquare> planned;
    for (const auto& b : *shown.planned)
        planned.push_back({room(b.blueprint, b.at), b.at, true,
                           b.allowed ? BuildSquare::FREE : BuildSquare::REFUSED});
    const auto& units = sim.entity_registry();
    for (const u32 id : shown.army >= 0 ? units.ordered_unit_ids(shown.army) : std::vector<u32>{}) {
        const auto* e = units.find(id);
        if (!e || !e->is_unit() || e->destroyed() || e->is_killed()) continue;
        const auto& unit = static_cast<const sim::Unit&>(*e);
        if (unit.is_mobile() || !shown.near || !shown.near(unit)) continue;
        BuildSquare square{room(unit.blueprint_id(), unit.position()), unit.position(), true,
                           BuildSquare::FREE};
        // What would help it, or be helped, lights up with it. That is said once of what is to
        // come, so of its neighbours only one is lit (exe 0x0085a990).
        for (size_t i = 0; i < planned.size(); ++i) {
            if (planned[i].colour != BuildSquare::FREE || !side_by_side(planned[i].room, square.room) ||
                !ui::adjacency_helps(L, unit, (*shown.planned)[i].blueprint))
                continue;
            planned[i].colour = square.colour = BuildSquare::HELPED;
            break;
        }
        out.push_back(square);
    }
    out.insert(out.end(), planned.begin(), planned.end());
    return out;
}

} // namespace osc::renderer
