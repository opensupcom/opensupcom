#include "diagnostics/move_census.hpp"

#include "lua/sim_bindings.hpp"
#include "map/terrain.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/unit_command.hpp"

extern "C" {
#include <lua.h>
}

#include <algorithm>
#include <array>
#include <cstdlib>
#include <map>
#include <set>
#include <spdlog/spdlog.h>
#include <string>
#include <utility>
#include <vector>

namespace osc::diagnostics {
namespace {

struct AirSpeedRow {
    osc::u64 airborne_ticks = 0;
    osc::u64 stationary_ticks = 0;
    osc::u64 stationary_with_order = 0;  ///< ...while a command was queued
    osc::u64 stationary_attacking = 0;   ///< ...while that command was Attack
    osc::u32 worst_run = 0;              ///< longest consecutive stationary run
};

struct MoveCensus {
    std::map<std::string, AirSpeedRow> air_by_bp;
    std::map<osc::u32, osc::u32> stationary_run;  ///< entity -> current run
    osc::u64 air_ticks = 0;        ///< every air unit, every tick (denominator)
    osc::u64 airborne_ticks = 0;   ///< ...of those, actually off the ground
    osc::u64 stationary_ticks = 0;
    osc::u64 stationary_with_order = 0;
    osc::u64 stationary_attacking = 0;
    std::set<osc::u32> air_units_seen;
    std::set<osc::u32> air_units_stationary;
    osc::u64 building_air_ticks = 0;  // how many were being built
    osc::u64 building_air_still = 0;
    osc::u64 structures = 0;
    osc::u64 structures_on_water = 0;
    osc::u64 structures_on_water_forbidden = 0;
    std::map<std::string, osc::u64> on_water_by_bp;
    std::map<std::string, osc::u64> on_water_forbidden_by_bp;
    std::map<osc::i32, osc::u64> on_water_forbidden_by_army;
    /// By how deep the water is: at the shore the middle of a building may be a little below,
    /// which is no fault.
    std::map<std::string, osc::u64> on_water_forbidden_depth;
    double worst_depth = 0.0;
    std::string worst_depth_bp;

    // Dead aircraft that hang in the air: off the ground and not moving. By their position,
    // because the velocity of a dead unit is not kept up.
    std::map<osc::u32, std::array<float, 3>> dead_prev_pos;
    osc::u64 dead_air_ticks = 0;      ///< killed air units, every tick
    osc::u64 dead_aloft_ticks = 0;    ///< ...of those, off the ground
    osc::u64 dead_frozen_ticks = 0;   ///< ...of those, that did not MOVE
    osc::u64 dead_frozen_ballistic = 0;  ///< ...while motion_ballistic is TRUE
    std::map<osc::u32, osc::u32> dead_frozen_run;
    osc::u32 dead_frozen_worst_run = 0;
    /// In ticks without a break. A fall takes about 20.
    std::map<osc::u32, osc::u32> dead_aloft_run;
    osc::u32 dead_aloft_worst_run = 0;
    std::string dead_aloft_worst_bp;
    std::set<osc::u32> dead_air_seen;
    std::set<osc::u32> dead_air_frozen;
    std::map<std::string, osc::u64> dead_frozen_by_bp;
    /// At the end: dead and still in the air.
    osc::u64 dead_air_left_aloft = 0;
    std::map<std::string, osc::u64> dead_air_left_aloft_by_bp;
    double dead_air_worst_height = 0.0;
};

MoveCensus& move_census() {
    static MoveCensus c;
    return c;
}

} // namespace

bool move_census_enabled() {
    static const bool on = std::getenv("OSC_MOVE_CENSUS") != nullptr;
    return on;
}

namespace {
/// By Physics.BuildOnLayerCaps; without it, no.
bool blueprint_allows_water(lua_State* L, const std::string& bp_id) {
    static std::map<std::string, bool> cache;
    if (auto it = cache.find(bp_id); it != cache.end()) return it->second;
    bool water = false, seabed = false;
    if (L) {
        const int base = lua_gettop(L);
        lua_pushstring(L, "__blueprints");
        lua_rawget(L, LUA_GLOBALSINDEX);
        if (lua_istable(L, -1)) {
            lua_pushstring(L, bp_id.c_str());
            lua_rawget(L, -2);
            if (lua_istable(L, -1)) {
                lua_pushstring(L, "Physics");
                lua_rawget(L, -2);
                if (lua_istable(L, -1)) {
                    lua_pushstring(L, "BuildOnLayerCaps");
                    lua_rawget(L, -2);
                    if (lua_istable(L, -1)) {
                        lua_pushstring(L, "LAYER_Water");
                        lua_rawget(L, -2);
                        water = lua_toboolean(L, -1) != 0;
                        lua_pop(L, 1);
                        lua_pushstring(L, "LAYER_Seabed");
                        lua_rawget(L, -2);
                        seabed = lua_toboolean(L, -1) != 0;
                        lua_pop(L, 1);
                    }
                }
            }
        }
        lua_settop(L, base);
    }
    const bool ok = water || seabed;
    cache[bp_id] = ok;
    return ok;
}

} // namespace

void move_census_sample_tick(osc::sim::SimState& sim) {
    auto& c = move_census();
    auto* census_terrain = sim.terrain();
    sim.entity_registry().for_each([&](const osc::sim::Entity& e) {
        if (e.destroyed() || !e.is_unit()) return;
        const auto& u = static_cast<const osc::sim::Unit&>(e);
        // First, because the dead are left out below.
        if (u.is_air_unit() && u.is_killed()) {
            c.dead_air_ticks++;
            c.dead_air_seen.insert(u.entity_id());
            // By where it is; current_altitude_ is not kept up for one that falls.
            const auto& p = u.position();
            const float ground =
                census_terrain ? census_terrain->get_surface_height(p.x, p.z)
                               : 0.0f;
            auto& prev = c.dead_prev_pos[u.entity_id()];
            const float mdx = p.x - prev[0], mdy = p.y - prev[1],
                        mdz = p.z - prev[2];
            const bool had_prev = !(prev[0] == 0 && prev[1] == 0 &&
                                    prev[2] == 0);
            prev = {p.x, p.y, p.z};
            if (p.y - ground > 0.5f) {
                c.dead_aloft_ticks++;
                const osc::u32 ar = ++c.dead_aloft_run[u.entity_id()];
                if (ar > c.dead_aloft_worst_run) {
                    c.dead_aloft_worst_run = ar;
                    c.dead_aloft_worst_bp = u.blueprint_id();
                }
                if (had_prev &&
                    mdx * mdx + mdy * mdy + mdz * mdz <= 1e-6f) {
                    c.dead_frozen_ticks++;
                    if (u.motion_ballistic()) c.dead_frozen_ballistic++;
                    c.dead_air_frozen.insert(u.entity_id());
                    c.dead_frozen_by_bp[u.blueprint_id()]++;
                    const osc::u32 r = ++c.dead_frozen_run[u.entity_id()];
                    if (r > c.dead_frozen_worst_run)
                        c.dead_frozen_worst_run = r;
                } else {
                    c.dead_frozen_run[u.entity_id()] = 0;
                }
            } else {
                c.dead_frozen_run[u.entity_id()] = 0;
                c.dead_aloft_run[u.entity_id()] = 0;
            }
        }
        if (!u.is_air_unit() || u.is_killed()) return;
        // One that is being built stands still, and rightly, so it is counted apart.
        if (u.is_being_built()) {
            c.building_air_ticks++;
            const auto& bv = u.velocity();
            if (bv.x * bv.x + bv.z * bv.z <= 1e-6f) c.building_air_still++;
            return;
        }
        c.air_ticks++;
        c.air_units_seen.insert(u.entity_id());
        // One that has landed is at 0.
        if (u.current_altitude() <= 0.5f) return;
        c.airborne_ticks++;
        const auto& v = u.velocity();
        const float speed2 = v.x * v.x + v.z * v.z;
        auto& row = c.air_by_bp[u.blueprint_id()];
        row.airborne_ticks++;
        if (speed2 > 1e-6f) {
            c.stationary_run[u.entity_id()] = 0;
            return;
        }
        c.stationary_ticks++;
        c.air_units_stationary.insert(u.entity_id());
        row.stationary_ticks++;
        const bool has_order = !u.command_queue().empty();
        if (has_order) {
            c.stationary_with_order++;
            row.stationary_with_order++;
            if (u.command_queue().front().type ==
                osc::sim::CommandType::Attack) {
                c.stationary_attacking++;
                row.stationary_attacking++;
            }
        }
        const osc::u32 run = ++c.stationary_run[u.entity_id()];
        if (run > row.worst_run) row.worst_run = run;
    });
}

/// All buildings, once at the end.
void move_census_sweep_structures(osc::sim::SimState& sim, lua_State* L) {
    auto& c = move_census();
    auto* terrain = sim.terrain();
    if (!terrain) return;
    const float water = terrain->water_elevation();
    sim.entity_registry().for_each([&](const osc::sim::Entity& e) {
        if (e.destroyed() || !e.is_unit()) return;
        const auto& u = static_cast<const osc::sim::Unit&>(e);
        if (!u.has_category("STRUCTURE")) return;
        c.structures++;
        const auto& p = u.position();
        if (terrain->get_terrain_height(p.x, p.z) >= water) return;
        c.structures_on_water++;
        c.on_water_by_bp[u.blueprint_id()]++;
        if (!blueprint_allows_water(L, u.blueprint_id())) {
            c.structures_on_water_forbidden++;
            c.on_water_forbidden_by_bp[u.blueprint_id()]++;
            c.on_water_forbidden_by_army[u.army() + 1]++;
            const double depth = water - terrain->get_terrain_height(p.x, p.z);
            const char* bucket = depth <= 0.5   ? "<=0.5 ogrids (shoreline)"
                                 : depth <= 1.0 ? "0.5-1.0 ogrids"
                                 : depth <= 2.0 ? "1.0-2.0 ogrids"
                                                : ">2.0 ogrids (IN THE SEA)";
            c.on_water_forbidden_depth[bucket]++;
            if (depth > c.worst_depth) {
                c.worst_depth = depth;
                c.worst_depth_bp = u.blueprint_id();
            }
        }
    });
    // And the dead aircraft.
    sim.entity_registry().for_each([&](const osc::sim::Entity& e) {
        if (e.destroyed() || !e.is_unit()) return;
        const auto& u = static_cast<const osc::sim::Unit&>(e);
        if (!u.is_air_unit() || !u.is_killed()) return;
        const auto& p = u.position();
        const double h = p.y - terrain->get_surface_height(p.x, p.z);
        if (h <= 0.5) return;
        c.dead_air_left_aloft++;
        c.dead_air_left_aloft_by_bp[u.blueprint_id()]++;
        if (h > c.dead_air_worst_height) c.dead_air_worst_height = h;
    });
}

void move_census_report() {
    const auto& c = move_census();
    spdlog::info("[MOVE-CENSUS] AIR: {} air-unit-ticks over {} distinct "
                 "air units; {} of them AIRBORNE; STATIONARY-IN-AIR {} "
                 "({:.2f}% of airborne) across {} distinct units | of the "
                 "stationary ticks {} had a queued order, {} of those an "
                 "Attack",
                 c.air_ticks, c.air_units_seen.size(), c.airborne_ticks,
                 c.stationary_ticks,
                 c.airborne_ticks
                     ? 100.0 * static_cast<double>(c.stationary_ticks) /
                           static_cast<double>(c.airborne_ticks)
                     : 0.0,
                 c.air_units_stationary.size(), c.stationary_with_order,
                 c.stationary_attacking);
    spdlog::info("[MOVE-CENSUS] EXCLUDED: {} air-unit-ticks with "
                 "is_being_built() true, {} of them motionless — an aircraft "
                 "on a factory build pad is attached to the build bone and is "
                 "MEANT to be still, so it is not part of the row above",
                 c.building_air_ticks, c.building_air_still);
    std::vector<std::pair<osc::u64, std::string>> worst;
    for (const auto& [bp, r] : c.air_by_bp)
        if (r.stationary_ticks) worst.push_back({r.stationary_ticks, bp});
    std::sort(worst.rbegin(), worst.rend());
    for (size_t k = 0; k < worst.size() && k < 10; k++) {
        const auto& r = c.air_by_bp.at(worst[k].second);
        spdlog::info("[MOVE-CENSUS]   {:12s} airborne={} stationary={} "
                     "({:.1f}%) withOrder={} attacking={} longestRun={} ticks",
                     worst[k].second, r.airborne_ticks, r.stationary_ticks,
                     r.airborne_ticks
                         ? 100.0 * static_cast<double>(r.stationary_ticks) /
                               static_cast<double>(r.airborne_ticks)
                         : 0.0,
                     r.stationary_with_order, r.stationary_attacking,
                     r.worst_run);
    }
    spdlog::info("[MOVE-CENSUS] WATER: {} live structures; {} stand on "
                 "water; {} of those on water their own BuildOnLayerCaps "
                 "FORBIDS (that subset is the engine's fault)",
                 c.structures, c.structures_on_water,
                 c.structures_on_water_forbidden);
    for (const auto& [bp, n] : c.on_water_forbidden_by_bp)
        spdlog::info("[MOVE-CENSUS]   forbidden-on-water {:12s} x{}", bp, n);
    for (const auto& [army, n] : c.on_water_forbidden_by_army)
        spdlog::info("[MOVE-CENSUS]   forbidden-on-water army {} x{}", army, n);
    for (const auto& [bucket, n] : c.on_water_forbidden_depth)
        spdlog::info("[MOVE-CENSUS]   ...how far under the water line: {} x{}",
                     bucket, n);
    if (c.structures_on_water_forbidden)
        spdlog::info("[MOVE-CENSUS]   ...deepest: {:.2f} ogrids under, a {}",
                     c.worst_depth, c.worst_depth_bp);
    const auto& ac = osc::sim::ai_build_site_census();
    std::string rules;
    for (const auto& [rule, n] : ac.refused_by_rule)
        rules += " " + rule + "=" + std::to_string(n);
    spdlog::info("[MOVE-CENSUS] AI SITES: brain:BuildStructure orders — "
                 "{} accepted as asked, {} SNAPPED to the nearest valid "
                 "position, {} refused (no valid position in range); "
                 "FindPlaceToBuild found no place {} times "
                 "| COST: {} can_build_at from FindPlaceToBuild + {} from the "
                 "nearest-valid search | refusedBy:{}",
                 ac.accepted_as_asked, ac.snapped, ac.refused, ac.no_slot,
                 ac.slot_probes, ac.snap_probes,
                 rules.empty() ? " -" : rules);
    const auto& rc = osc::sim::build_start_range_census();
    spdlog::info("[MOVE-CENSUS] BUILD RANGE: {} BuildMobile starts; {} "
                 "began OUT OF RANGE ({:.2f}%); worst excess {:.1f} ogrids "
                 "(distance {:.1f} vs reach {:.1f}) by #{} '{}' building '{}'",
                 rc.starts, rc.out_of_range,
                 rc.starts ? 100.0 * static_cast<double>(rc.out_of_range) /
                                 static_cast<double>(rc.starts)
                           : 0.0,
                 rc.worst_excess, rc.worst_distance, rc.worst_reach,
                 rc.worst_builder, rc.worst_builder_bp, rc.worst_target_bp);
    // First how many have died at all.
    const auto& dc313 = osc::sim::death_census();
    spdlog::info("[MOVE-CENSUS] DEAD AIR: {} killed-air-unit-ticks over "
                 "{} distinct dead aircraft; {} of those ticks ALOFT; FROZEN "
                 "ALOFT (zero velocity) {} ({:.2f}% of aloft) across {} "
                 "distinct units, {} of them with ballistic motion still set; "
                 "longest frozen run {} ticks | crash-phase denominator: {} "
                 "air deaths, {} reached OnImpact, {} destroyed pre-impact, {} "
                 "unresolved",
                 c.dead_air_ticks, c.dead_air_seen.size(), c.dead_aloft_ticks,
                 c.dead_frozen_ticks,
                 c.dead_aloft_ticks
                     ? 100.0 * static_cast<double>(c.dead_frozen_ticks) /
                           static_cast<double>(c.dead_aloft_ticks)
                     : 0.0,
                 c.dead_air_frozen.size(), c.dead_frozen_ballistic,
                 c.dead_frozen_worst_run, dc313.air_deaths,
                 dc313.air_deaths_impact, dc313.air_deaths_nofall,
                 dc313.air_deaths - dc313.air_deaths_impact -
                     dc313.air_deaths_nofall);
    for (const auto& [bp, n] : c.dead_frozen_by_bp)
        spdlog::info("[MOVE-CENSUS]   frozen-aloft {:12s} x{} ticks", bp, n);
    spdlog::info("[MOVE-CENSUS] STUCK ALOFT: longest run a killed "
                 "aircraft spent continuously off the ground was {} ticks "
                 "({}). A 40-ogrid fall lands in about 20, so anything far "
                 "above that never came down",
                 c.dead_aloft_worst_run,
                 c.dead_aloft_worst_bp.empty() ? "-" : c.dead_aloft_worst_bp);
    spdlog::info("[MOVE-CENSUS] AT RUN END: {} killed air unit(s) still "
                 "registered and still off the ground, worst height {:.2f} "
                 "ogrids",
                 c.dead_air_left_aloft, c.dead_air_worst_height);
    for (const auto& [bp, n] : c.dead_air_left_aloft_by_bp)
        spdlog::info("[MOVE-CENSUS]   left-aloft {:12s} x{}", bp, n);
}

} // namespace osc::diagnostics
