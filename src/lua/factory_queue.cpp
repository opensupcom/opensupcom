#include "lua/factory_queue.hpp"

#include "core/game_state.hpp"
#include "sim/entity_registry.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

#include <spdlog/spdlog.h>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc::lua {

void FactoryQueueDisplay::set_current(lua_State* L, sim::Unit* factory) {
    if (!factory) { lua_newtable(L); return; }
    current_factory_id_ = factory->entity_id();
    push_queue_table(L, factory);
}

void FactoryQueueDisplay::peek(lua_State* L, sim::Unit* factory) {
    if (!factory) { lua_newtable(L); return; }
    push_queue_table(L, factory);
}

void FactoryQueueDisplay::push_queue_table(lua_State* L, sim::Unit* factory) {
    lua_newtable(L);
    if (!factory) return;
    // The unit's own orders as rows. The scripts read `id` and `count`; `type` is ours.
    const auto rows = factory->display_build_queue();
    for (size_t i = 0; i < rows.size(); ++i) {
        lua_newtable(L);
        lua_pushstring(L, "id");
        lua_pushstring(L, rows[i].blueprint_id.c_str());
        lua_rawset(L, -3);
        lua_pushstring(L, "count");
        lua_pushnumber(L, rows[i].count);
        lua_rawset(L, -3);
        lua_pushstring(L, "type");
        lua_pushstring(L, "default");
        lua_rawset(L, -3);
        lua_rawseti(L, -2, static_cast<int>(i + 1));
    }
}

bool dispatch_queue_changed(lua_State* uiL, sim::SimState& sim,
                            FactoryQueueDisplay& fq, u32& cached_fid,
                            std::vector<sim::BuildQueueEntry>& cached_rows) {
    if (!uiL) return false;
    const u32 fid = fq.current_factory_id();
    sim::Unit* watched = nullptr;
    std::vector<sim::BuildQueueEntry> rows;
    if (fid != 0) {
        auto* e = sim.entity_registry().find(fid);
        if (e && e->is_unit() && !e->destroyed()) {
            watched = static_cast<sim::Unit*>(e);
            rows = watched->display_build_queue();
        }
    }

    bool changed = (fid != cached_fid) || rows.size() != cached_rows.size();
    for (size_t i = 0; !changed && i < rows.size(); ++i)
        changed = rows[i].blueprint_id != cached_rows[i].blueprint_id ||
                  rows[i].count != cached_rows[i].count;
    if (!changed) return false;

    cached_fid = fid;
    cached_rows = rows;
    // Nothing on show is no change: the scripts have set up the panel anew already.
    if (!watched) return false;

    if (!osc::core::push_gamemain_or_global(uiL, "OnQueueChanged")) {
        lua_pop(uiL, 1);
        return false;
    }
    fq.peek(uiL, watched);
    if (lua_pcall(uiL, 1, 0, 0) != 0) {
        spdlog::warn("OnQueueChanged error: {}",
                     lua_tostring(uiL, -1) ? lua_tostring(uiL, -1)
                                           : "(unknown)");
        lua_pop(uiL, 1);
        return false;
    }
    return true;
}

} // namespace osc::lua
