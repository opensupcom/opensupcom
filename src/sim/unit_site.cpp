// What lies where a unit is to put something up (CUnitMobileBuildTask). It is reclaimed first,
// by the builder itself and one after the other, but for the wreck of a building of the same
// kind: that one stays until the new building is begun, which then has a part of itself already.
// Addresses are SupremeCommander.exe; FAF's program has the same code 0x6ad0 lower.

#include "core/game_profile.hpp"
#include "sim/entity_registry.hpp"
#include "sim/sim_state.hpp"
#include "sim/surface_contact.hpp"
#include "sim/unit.hpp"

#include <algorithm>
#include <cctype>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

#include <spdlog/spdlog.h>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

namespace osc::sim {
namespace {

bool same_name(std::string_view a, std::string_view b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](unsigned char x, unsigned char y) {
        return std::tolower(x) == std::tolower(y);
    });
}

/// Is it a wreck of what this building may be built on: Economy.RebuildBonusIds of the one has
/// AssociatedBP of the other, which the scripts give a wreck (0x005fdc44, 0x005fdc86)?
bool is_wreck_for(lua_State* L, const Entity& prop, const std::string& building) {
    if (prop.lua_table_ref() < 0) return false;
    const int top = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, prop.lua_table_ref());
    lua_pushstring(L, "AssociatedBP");
    lua_gettable(L, -2);
    const std::string kind = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    for (const char* step : {building.c_str(), "Economy", "RebuildBonusIds"}) {
        if (!lua_istable(L, -1)) break;
        lua_pushstring(L, step);
        lua_gettable(L, -2);
    }
    bool found = false;
    if (!kind.empty() && lua_istable(L, -1))
        for (int i = 1, n = luaL_getn(L, -1); i <= n && !found; ++i) {
            lua_rawgeti(L, -1, i);
            found = lua_isstring(L, -1) && same_name(lua_tostring(L, -1), kind);
            lua_pop(L, 1);
        }
    lua_settop(L, top);
    return found;
}

/// builder:GetRebuildBonus(blueprint), if it answers with a number (0x005fdde4).
std::optional<f32> rebuild_bonus(lua_State* L, const Unit& builder, const std::string& building) {
    std::optional<f32> bonus;
    if (builder.lua_table_ref() < 0) return bonus;
    const int top = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, builder.lua_table_ref());
    lua_pushstring(L, "GetRebuildBonus");
    lua_gettable(L, top + 1);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, top + 1);
        lua_pushstring(L, "__blueprints");
        lua_rawget(L, LUA_GLOBALSINDEX);
        lua_pushstring(L, building.c_str());
        lua_gettable(L, -2);
        lua_remove(L, -2);
        if (lua_pcall(L, 2, 1, 0) != 0)
            spdlog::warn("GetRebuildBonus error: {}", lua_tostring(L, -1));
        else if (lua_isnumber(L, -1))
            bonus = static_cast<f32>(lua_tonumber(L, -1));
    }
    lua_settop(L, top);
    return bonus;
}

} // namespace

/// The nearest to the builder of what lies in the ogrids of its footprint (0x005fd970). What the
/// script says cannot be reclaimed is left out, or the builder would try for ever.
Entity* Unit::lies_on_site(const UnitCommand& cmd, const SimContext& ctx) const {
    static const CategoryName kObstructs{"OBSTRUCTSBUILDING"};
    const GroundRect foot = read_skirt(ctx.L, cmd.blueprint_id, /*foot_only=*/true)
                                .at(cmd.target_pos.x, cmd.target_pos.z);
    const ContactBox site{
        {(foot.x0 + foot.x1) * 0.5f, cmd.target_pos.y, (foot.z0 + foot.z1) * 0.5f},
        {{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}},
        {(foot.x1 - foot.x0) * 0.5f, 1000, (foot.z1 - foot.z0) * 0.5f}};
    Entity* nearest = nullptr;
    f32 least = std::numeric_limits<f32>::infinity();
    for (const u32 id : ctx.registry.collect_collision_in_rect(foot.x0, foot.z0, foot.x1, foot.z1)) {
        auto* e = ctx.registry.find(id);
        if (!e || !e->is_prop() || !may_reclaim(*e) || !body_in_box(*e, site)) continue;
        if (faf_reclaims_only_what_obstructs() && !e->has_category(kObstructs)) continue;
        const f32 x = position().x - e->position().x, y = position().y - e->position().y,
                  z = position().z - e->position().z;
        const f32 away = x * x + y * y + z * z;
        if (away >= least) continue;
        least = away;
        nearest = e;
    }
    return nearest;
}

/// True while there is something to be reclaimed first. When nothing is left the builder sets
/// out for the site (0x005fdf66 to 0x005fdfbc), and does not look again.
bool Unit::clears_site(const UnitCommand& cmd, f64 dt, SimContext& ctx) {
    if (site_.order != cmd.queue_serial) site_ = {cmd.queue_serial};
    if (site_.clearing != 0) {
        if (reclaim(site_.clearing, dt, ctx)) return true;
        end_task(ctx.L, ctx.registry, ctx.pathfinding_grid);
        work_walk_ = {};
        site_.clearing = 0;
        if (!is_current_order(cmd)) return true;
    }
    const Entity* found = lies_on_site(cmd, ctx);
    if (!found) return false;
    // Only one that lies exactly there (0x005fdd2d), and what has been reclaimed of it is lost.
    const f32 x = cmd.target_pos.x - found->position().x, z = cmd.target_pos.z - found->position().z;
    if (x * x + z * z < 1e-6f && is_wreck_for(ctx.L, *found, cmd.blueprint_id)) {
        const u32 wreck = found->entity_id();
        const f32 left = found->fraction_complete();
        if (const auto bonus = rebuild_bonus(ctx.L, *this, cmd.blueprint_id)) {
            site_.wreck = wreck;
            site_.share = *bonus * left;
            return !is_current_order(cmd);
        }
    }
    site_.clearing = found->entity_id();
    return true;
}

/// The building is there, and its script has not yet heard who builds it (0x005fe7ec). FAF's looks
/// for the wreck then, so it has to be there still: it goes at the end of the tick.
void Unit::take_wreck(const UnitCommand& cmd, SimState& sim) {
    if (site_.order != cmd.queue_serial || site_.wreck == 0) return;
    if (auto* wreck = sim.entity_registry().find(site_.wreck)) sim.queue_destroy(*wreck);
    site_.wreck = 0;
}

} // namespace osc::sim
