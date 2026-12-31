#include "renderer/build_squares.hpp"

#include "ui/command_mode.hpp"

#include <cmath>
#include <map>
#include <unordered_map>

namespace osc::renderer {

std::vector<OrderedSite> ordered_sites(const picture::Picture& picture, i32 army) {
    std::vector<OrderedSite> out;
    std::unordered_map<u64, size_t> known;
    for (const auto& unit : picture.units) {
        if (!unit.orders || unit.destroyed || unit.killed || (army >= 0 && unit.army != army)) continue;
        const auto& queue = unit.orders->queue;
        for (size_t i = 0; i < queue.size(); ++i) {
            const auto& order = queue[i];
            if (order.building.empty()) continue;
            const auto [at, first] = known.try_emplace(order.id, out.size());
            if (first) out.push_back({order.id, order.building, order.site});
            // The builder's first order, and there is something to build (exe 0x008591a0).
            if (i == 0 && unit.orders->building) out[at->second].begun = true;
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

std::vector<BuildSquare> build_squares(lua_State* L, const picture::Picture& picture,
                                       const SquaresShown& shown) {
    std::vector<BuildSquare> out;
    std::map<std::string, sim::Skirt> skirts;
    const auto room = [&](const std::string& blueprint, const Vector3& at) {
        const auto [found, first] = skirts.try_emplace(blueprint);
        if (first) found->second = sim::read_skirt(L, blueprint);
        return found->second.at(at.x, at.z);
    };

    if (const auto* sites = shown.ordered) {
        const auto* drag = shown.dragged;
        for (const auto& site : *sites) {
            if (!drag || drag->order == 0 || drag->order != site.order) continue;
            const auto at = drag->moved ? Vector3{drag->x, drag->y, drag->z} : site.at;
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
    for (const auto& unit : picture.units) {
        if (shown.army < 0 || unit.army != shown.army || unit.destroyed || unit.killed) continue;
        if (unit.mobile || !shown.near || !shown.near(unit)) continue;
        const Vector3& at = unit.place.position;
        BuildSquare square{room(unit.blueprint, at), at, true, BuildSquare::FREE};
        // What would help it, or be helped, lights up with it. That is said once of what is to
        // come, so of its neighbours only one is lit (exe 0x0085a990).
        for (size_t i = 0; i < planned.size(); ++i) {
            if (planned[i].colour != BuildSquare::FREE || !side_by_side(planned[i].room, square.room) ||
                !ui::adjacency_helps(L, unit.id, (*shown.planned)[i].blueprint))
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
