#include "lua/moho_bindings.hpp"
#include "lua/engine_stats.hpp"
#include "lua/lua_shape.hpp"
#include "lua/lua_stubs.hpp"  // shared thunks, so --dump-stubs can name what a stub answers
#include "lua/bindings/moho_internal.hpp"
#include "lua/sim_bindings.hpp"
#include "lua/category_utils.hpp"
#include "lua/lua_json.hpp"
#include "video/video_decoder.hpp"
#include "map/scmap_parser.hpp"
#include "renderer/terrain_preview.hpp"
#include "lua/factory_queue.hpp"
#include "lua/session_chat.hpp"
#include "lua/sync_channel.hpp"
#include "lua/lua_state.hpp"
#include "sim/army_brain.hpp"
#include "sim/bone_data.hpp"
#include "sim/entity.hpp"
#include "sim/entity_registry.hpp"
#include "sim/ieffect.hpp"
#include "sim/manipulator.hpp"
#include "sim/sim_state.hpp"
#include "sim/thread_manager.hpp"
#include "map/visibility_grid.hpp"
#include "sim/unit.hpp"
#include "sim/navigator.hpp"
#include "sim/platoon.hpp"
#include "sim/projectile.hpp"
#include "sim/unit_command.hpp"
#include "map/pathfinder.hpp"
#include "map/pathfinding_grid.hpp"
#include "sim/weapon.hpp"
#include "blueprints/blueprint_store.hpp"
#include "scripts/game.hpp"
#include "audio/sound_manager.hpp"
#include "ui/console_command.hpp"
#include "ui/console_var.hpp"
#include "ui/edit_control.hpp"
#include "ui/ui_control.hpp"

#include <cstdio>
#include <unordered_set>
#include "ui/world_view.hpp"
#include "ui/font_metrics_provider.hpp"
#include "ui/keymap.hpp"
#include "ui/wld_ui_provider.hpp"
#include "renderer/renderer.hpp"
#include "ui/input_handler.hpp"
#include "sim/sim_callback_queue.hpp"
#include "map/terrain.hpp"
#include "vfs/virtual_file_system.hpp"
#include "core/front_end_data.hpp"
#include "core/game_state.hpp"
#include "core/localization.hpp"
#include "core/preferences.hpp"
#include "lua/mp_net_state.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <set>
#include <sstream>
#include <vector>
#include <mutex>
#include <string>
#include "lua/lua_profiler.hpp"   // note_cfunction_name
#include <spdlog/spdlog.h>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc::lua {

sim::SimState* get_sim(lua_State* L) {
    lua_pushstring(L, "osc_sim_state");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* sim = static_cast<sim::SimState*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return sim;
}

// -- From a table to the object behind it, see lua_handles.hpp --
namespace {

int absolute(lua_State* L, int idx) {
    return idx < 0 && idx > LUA_REGISTRYINDEX ? lua_gettop(L) + idx + 1 : idx;
}

/// An address the table claims. For comparing only.
const void* claimed(lua_State* L, int idx, const char* key) {
    lua_pushstring(L, key);
    lua_rawget(L, idx);
    const void* p = lua_isuserdata(L, -1) ? lua_touserdata(L, -1) : nullptr;
    lua_pop(L, 1);
    return p;
}

bool number_field(lua_State* L, int idx, const char* key, f64& out) {
    lua_pushstring(L, key);
    lua_rawget(L, idx);
    const bool ok = lua_isnumber(L, -1) != 0;
    if (ok) out = lua_tonumber(L, -1);
    lua_pop(L, 1);
    return ok;
}

/// The running sim, unless the table was made by an earlier session.
sim::SimState* session_of(lua_State* L, int idx) {
    f64 generation = 0;
    if (number_field(L, idx, "_c_sim_gen", generation) &&
        static_cast<u32>(generation) != sim::SimState::sim_generation())
        return nullptr;
    return get_sim(L);
}

/// The registered entity `id` if it lives at `address`. A table without an id
/// (one built by hand) is looked up by its address instead.
sim::Entity* registered(sim::SimState& sim, u32 id, const void* address) {
    if (!address) return nullptr;
    if (id != 0) {
        auto* e = sim.entity_registry().find(id);
        return e == address ? e : nullptr;
    }
    for (u32 live : sim.entity_registry().ordered_ids())
        if (auto* e = sim.entity_registry().find(live); e == address) return e;
    return nullptr;
}

} // namespace

unsigned handle_entity_id(lua_State* L, int idx) {
    idx = absolute(L, idx);
    if (!lua_istable(L, idx)) return 0;
    // `_entity_id` is what the engine writes, `EntityId` what shipped scripts
    // keep, `_c_entity_id` a blip's.
    for (const char* key : {"_entity_id", "EntityId", "_c_entity_id"}) {
        f64 id = 0;
        if (number_field(L, idx, key, id) && id > 0) return static_cast<u32>(id);
    }
    return 0;
}

void push_entity_id(lua_State* L, unsigned id) {
    char text[16];
    std::snprintf(text, sizeof text, "%u", id);
    lua_pushstring(L, text);
}

void set_handle_entity_id(lua_State* L, int idx, unsigned id) {
    idx = absolute(L, idx);
    lua_pushstring(L, "_entity_id");
    lua_pushnumber(L, id);
    lua_rawset(L, idx);
}

sim::Entity* check_entity(lua_State* L, int idx) {
    idx = absolute(L, idx);
    if (!lua_istable(L, idx)) return nullptr;
    auto* sim = session_of(L, idx);
    if (!sim) return nullptr;
    return registered(*sim, handle_entity_id(L, idx),
                      claimed(L, idx, "_c_object"));
}

sim::Unit* check_unit(lua_State* L, int idx) {
    auto* e = check_entity(L, idx);
    return e && e->is_unit() ? static_cast<sim::Unit*>(e) : nullptr;
}

sim::Projectile* check_projectile(lua_State* L, int idx) {
    auto* e = check_entity(L, idx);
    return e && e->is_projectile() ? static_cast<sim::Projectile*>(e) : nullptr;
}

sim::Unit* check_owner_unit(lua_State* L, int idx) {
    idx = absolute(L, idx);
    if (!lua_istable(L, idx)) return nullptr;
    auto* sim = session_of(L, idx);
    if (!sim) return nullptr;
    f64 id = 0;
    number_field(L, idx, "_c_owner_id", id);
    auto* e = registered(*sim, static_cast<u32>(id), claimed(L, idx, "_c_unit"));
    return e && e->is_unit() ? static_cast<sim::Unit*>(e) : nullptr;
}

sim::Weapon* check_weapon(lua_State* L, int idx) {
    idx = absolute(L, idx);
    const auto* unit = check_owner_unit(L, idx);
    if (!unit) return nullptr;
    const void* address = claimed(L, idx, "_c_object");
    for (const auto& w : unit->weapons())
        if (w.get() == address) return w.get();
    return nullptr;
}

sim::Navigator* check_navigator(lua_State* L, int idx) {
    idx = absolute(L, idx);
    auto* unit = check_owner_unit(L, idx);
    return unit && claimed(L, idx, "_c_object") == &unit->navigator()
               ? &unit->navigator()
               : nullptr;
}

sim::Manipulator* check_manipulator(lua_State* L, int idx) {
    idx = absolute(L, idx);
    if (!lua_istable(L, idx)) return nullptr;
    const void* address = claimed(L, idx, "_c_object");
    if (!address) return nullptr;
    if (claimed(L, idx, "_c_unit")) {
        const auto* unit = check_owner_unit(L, idx);
        if (!unit) return nullptr;
        for (const auto& m : unit->manipulators())
            if (m.get() == address) return m->is_destroyed() ? nullptr : m.get();
        return nullptr;
    }
    // No owner: every live manipulator is still on the waitable list.
    auto* m = static_cast<sim::Manipulator*>(const_cast<void*>(address));
    return sim::Waitable::is_live(Side::Match, m) && !m->is_destroyed() ? m : nullptr;
}

sim::ArmyBrain* check_brain(lua_State* L, int idx) {
    idx = absolute(L, idx);
    if (!lua_istable(L, idx)) return nullptr;
    auto* sim = session_of(L, idx);
    const void* address = claimed(L, idx, "_c_object");
    if (!sim || !address) return nullptr;
    for (size_t i = 0; i < sim->army_count(); ++i)
        if (auto* brain = sim->get_army(static_cast<i32>(i)); brain == address)
            return brain;
    return nullptr;
}

sim::Platoon* check_platoon(lua_State* L, int idx) {
    idx = absolute(L, idx);
    if (!lua_istable(L, idx)) return nullptr;
    auto* sim = session_of(L, idx);
    const void* address = claimed(L, idx, "_c_object");
    if (!sim || !address) return nullptr;
    // Every platoon table is made with both (set_instance_metatable).
    f64 id = 0, army = 0;
    if (!number_field(L, idx, "_c_platoon_id", id) ||
        !number_field(L, idx, "_c_army", army))
        return nullptr;
    const auto* brain = sim->get_army(static_cast<i32>(army));
    auto* p = brain ? brain->find_platoon(static_cast<u32>(id)) : nullptr;
    return p && p == address && !p->destroyed() ? p : nullptr;
}

audio::SoundManager* get_sound_mgr(lua_State* L) {
    lua_pushstring(L, "osc_sound_manager");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* mgr = static_cast<audio::SoundManager*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return mgr;
}

/// The __index of objects whose script class is not loaded. Upvalue 1 is the name of the
/// engine's method table, 2 the registry key of the script class or nil. Looks in the class
/// first and then in the method table, each time anew.
static int osc_instance_index(lua_State* L) {
    if (lua_isstring(L, lua_upvalueindex(2))) {
        lua_pushvalue(L, lua_upvalueindex(2));
        lua_rawget(L, LUA_REGISTRYINDEX); // registry[script_key]
        if (lua_istable(L, -1)) {
            lua_pushvalue(L, 2);  // key
            lua_gettable(L, -2);  // class[key] (follows the class chain)
            if (!lua_isnil(L, -1)) return 1; // leave value on top
            lua_pop(L, 2);        // pop nil + class
        } else {
            lua_pop(L, 1);        // pop non-table
        }
    }
    lua_getglobal(L, "moho");
    if (!lua_istable(L, -1)) { lua_pop(L, 1); lua_pushnil(L); return 1; }
    lua_pushvalue(L, lua_upvalueindex(1)); // moho methods name
    lua_rawget(L, -2);                     // moho[name]
    lua_remove(L, -2);                     // remove moho
    if (!lua_istable(L, -1)) { lua_pop(L, 1); lua_pushnil(L); return 1; }
    lua_pushvalue(L, 2);   // key
    lua_gettable(L, -2);   // class[key] (follows the class chain)
    lua_remove(L, -2);     // remove class, leave value

    // A name that is found in neither is logged once, with the class; Lua's own message cannot
    // say which object it was.
    if (lua_isnil(L, -1) && lua_isstring(L, 2)) {
        const char* cls = lua_tostring(L, lua_upvalueindex(1));
        const char* key = lua_tostring(L, 2);
        static std::set<std::string> warned;
        static std::mutex m;
        std::string id = std::string(cls ? cls : "?") + "." + (key ? key : "?");
        bool first;
        {
            std::lock_guard<std::mutex> lk(m);
            first = warned.insert(id).second;
        }
        if (first) {
            spdlog::warn("[moho-miss] {} resolved to nil — the receiver has "
                         "this instance metatable but neither the script class "
                         "nor moho.{} provides '{}'",
                         id, cls ? cls : "?", key ? key : "?");
        }
    }
    return 1;
}

void call_class_initialisers(lua_State* L, int tbl) {
    // Order and names are retail's (system/class.lua), and it passes no arguments for what the
    // engine creates.
    for (const char* fn : {"__init", "__post_init"}) {
        lua_pushstring(L, fn);
        lua_gettable(L, tbl); // through the class chain, not rawget
        if (!lua_isfunction(L, -1)) {
            lua_pop(L, 1);
            continue;
        }
        lua_pushvalue(L, tbl); // self
        if (lua_pcall(L, 1, 0, 0) != 0) {
            spdlog::warn("{} error: {}", fn, lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    }
}

void set_instance_metatable(lua_State* L, int tbl, const char* moho_methods,
                            const char* script_class_key) {
    // Marks a platoon's table, for whoever asks later whether the object is still there.
    if (std::strcmp(moho_methods, "platoon_methods") == 0) {
        lua_pushstring(L, "_c_object");
        lua_rawget(L, tbl);
        auto* platoon = static_cast<sim::Platoon*>(lua_touserdata(L, -1));
        lua_pop(L, 1);
        if (platoon) {
            lua_pushstring(L, "_c_platoon_id");
            lua_pushnumber(L, platoon->platoon_id());
            lua_rawset(L, tbl);
            lua_pushstring(L, "_c_army");
            lua_pushnumber(L, platoon->army_index());
            lua_rawset(L, tbl);
            lua_pushstring(L, "_c_sim_gen");
            lua_pushnumber(L, sim::SimState::sim_generation());
            lua_rawset(L, tbl);
        }
    }
    // The script class itself is the metatable if it is loaded, as in retail, so that the
    // scripts' tests for a class work.
    if (script_class_key) {
        lua_pushstring(L, script_class_key);
        lua_rawget(L, LUA_REGISTRYINDEX);
        if (lua_istable(L, -1)) {
            lua_setmetatable(L, tbl);
            return;
        }
        lua_pop(L, 1);
    }
    // Else one that looks the class up each time. One for each pair of names.
    lua_pushfstring(L, "__osc_imt_%s_%s", moho_methods,
                    script_class_key ? script_class_key : "");
    int key_idx = lua_gettop(L);
    lua_pushvalue(L, key_idx);
    lua_rawget(L, LUA_REGISTRYINDEX); // registry[cache_key]
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L); // mt
        lua_pushstring(L, "__index");
        lua_pushstring(L, moho_methods); // upvalue 1
        if (script_class_key)
            lua_pushstring(L, script_class_key); // upvalue 2
        else
            lua_pushnil(L);
        lua_pushcclosure(L, osc_instance_index, 2);
        lua_rawset(L, -3); // mt.__index = closure
        lua_pushvalue(L, key_idx);
        lua_pushvalue(L, -2); // mt
        lua_rawset(L, LUA_REGISTRYINDEX);
    }
    lua_setmetatable(L, tbl); // pops mt
    lua_pop(L, 1);            // pop cache_key
}

void push_instance(lua_State* L, const char* moho_methods,
                   const char* script_class_key, void* ptr, double generation) {
    lua_newtable(L);
    int tbl = lua_gettop(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, ptr);
    lua_rawset(L, tbl);
    if (generation >= 0.0) {
        lua_pushstring(L, "_c_sim_gen");
        lua_pushnumber(L, generation);
        lua_rawset(L, tbl);
    }
    osc::lua::set_instance_metatable(L, tbl, moho_methods, script_class_key);
}

osc::FrontEndData* get_front_end_data(lua_State* L) {
    lua_pushstring(L, "__osc_front_end_data");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* d = static_cast<osc::FrontEndData*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return d;
}

/// Bank and Cue from a sound table; false without them. `lod_cutoff` gets the name of the
/// variable that says how far the sound is heard, empty if there is none.
bool extract_sound_table(lua_State* L, int idx,
                         std::string& bank, std::string& cue,
                         std::string* lod_cutoff) {
    if (!lua_istable(L, idx)) return false;

    lua_pushstring(L, "Bank");
    lua_rawget(L, idx);
    if (lua_type(L, -1) != LUA_TSTRING) { lua_pop(L, 1); return false; }
    bank = lua_tostring(L, -1);
    lua_pop(L, 1);

    lua_pushstring(L, "Cue");
    lua_rawget(L, idx);
    if (lua_type(L, -1) != LUA_TSTRING) { lua_pop(L, 1); return false; }
    cue = lua_tostring(L, -1);
    lua_pop(L, 1);

    if (lod_cutoff) {
        lod_cutoff->clear();
        lua_pushstring(L, "LodCutoff");
        lua_rawget(L, idx);
        if (lua_type(L, -1) == LUA_TSTRING) {
            *lod_cutoff = lua_tostring(L, -1);
        }
        lua_pop(L, 1);
    }

    return true;
}

// {[1]=x, [2]=y, [3]=z}, with a metatable that also answers to x, y and z, because scripts use
// both.
static void push_vector_mt(lua_State* L) {
    lua_pushstring(L, "osc_vector_mt");
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (lua_istable(L, -1)) return;
    lua_pop(L, 1);

    lua_newtable(L);
    lua_pushstring(L, "__index");
    lua_pushcfunction(L, [](lua_State* Ls) -> int {
        const char* key = lua_tostring(Ls, 2);
        if (key && key[1] == '\0') {
            if (key[0] == 'x') { lua_rawgeti(Ls, 1, 1); return 1; }
            if (key[0] == 'y') { lua_rawgeti(Ls, 1, 2); return 1; }
            if (key[0] == 'z') { lua_rawgeti(Ls, 1, 3); return 1; }
        }
        lua_pushnil(Ls);
        return 1;
    });
    lua_rawset(L, -3);
    lua_pushstring(L, "__newindex");
    lua_pushcfunction(L, [](lua_State* Ls) -> int {
        const char* key = lua_tostring(Ls, 2);
        if (key && key[1] == '\0') {
            if (key[0] == 'x') { lua_pushvalue(Ls, 3); lua_rawseti(Ls, 1, 1); return 0; }
            if (key[0] == 'y') { lua_pushvalue(Ls, 3); lua_rawseti(Ls, 1, 2); return 0; }
            if (key[0] == 'z') { lua_pushvalue(Ls, 3); lua_rawseti(Ls, 1, 3); return 0; }
        }
        lua_rawset(Ls, 1);
        return 0;
    });
    lua_rawset(L, -3);

    lua_pushstring(L, "osc_vector_mt");
    lua_pushvalue(L, -2);
    lua_rawset(L, LUA_REGISTRYINDEX);
}

void push_vector3(lua_State* L, const sim::Vector3& v) {
    lua_newtable(L);
    lua_pushnumber(L, 1);
    lua_pushnumber(L, v.x);
    lua_settable(L, -3);
    lua_pushnumber(L, 2);
    lua_pushnumber(L, v.y);
    lua_settable(L, -3);
    lua_pushnumber(L, 3);
    lua_pushnumber(L, v.z);
    lua_settable(L, -3);
    push_vector_mt(L);
    lua_setmetatable(L, -2);
}

void push_vector2(lua_State* L, f32 x, f32 y) {
    lua_newtable(L);
    lua_pushnumber(L, x);
    lua_rawseti(L, -2, 1);
    lua_pushnumber(L, y);
    lua_rawseti(L, -2, 2);
    push_vector_mt(L);
    lua_setmetatable(L, -2);
}

bool read_vector3(lua_State* L, int idx, sim::Vector3& out) {
    if (!lua_istable(L, idx)) return false;
    if (idx < 0) idx = lua_gettop(L) + idx + 1;
    f32 v[3];
    const auto read = [&](auto&& push_key) {
        for (int i = 0; i < 3; ++i) {
            push_key(i);
            const bool number = lua_isnumber(L, -1) != 0;
            v[i] = static_cast<f32>(lua_tonumber(L, -1));
            lua_pop(L, 1);
            if (!number) return false;
        }
        return true;
    };
    static const char* const names[] = {"x", "y", "z"};
    if (!read([&](int i) { lua_rawgeti(L, idx, i + 1); }) &&
        !read([&](int i) { lua_pushstring(L, names[i]); lua_rawget(L, idx); }))
        return false;
    out = {v[0], v[1], v[2]};
    return true;
}

/// By the name of a threat type; 0 if it does not apply, such as "Commander" for another unit.
f32 get_unit_threat_for_type(const sim::Unit* unit, const char* type) {
    if (!type || !unit) return 0;

    if (std::strcmp(type, "AntiSurface") == 0 ||
        std::strcmp(type, "Surface") == 0 ||
        std::strcmp(type, "Land") == 0) {
        return unit->surface_threat();
    }
    if (std::strcmp(type, "AntiAir") == 0 ||
        std::strcmp(type, "Air") == 0) {
        return unit->air_threat();
    }
    if (std::strcmp(type, "Sub") == 0 ||
        std::strcmp(type, "SubSurface") == 0) {
        return unit->sub_threat();
    }
    if (std::strcmp(type, "Economy") == 0) {
        return unit->economy_threat();
    }
    if (std::strcmp(type, "Commander") == 0) {
        return unit->has_category("COMMAND") ? unit->surface_threat() : 0;
    }
    if (std::strcmp(type, "Structures") == 0) {
        return unit->has_category("STRUCTURE") ? unit->surface_threat() : 0;
    }
    if (std::strcmp(type, "StructuresNotMex") == 0) {
        return (unit->has_category("STRUCTURE") &&
                !unit->has_category("MASSEXTRACTION"))
                   ? unit->surface_threat()
                   : 0;
    }
    if (std::strcmp(type, "Overall") == 0) {
        return unit->surface_threat() + unit->air_threat() +
               unit->sub_threat() + unit->economy_threat();
    }
    return unit->surface_threat() + unit->air_threat() +
           unit->sub_threat() + unit->economy_threat();
}

/// The control's OnInit, which every control gets after it was made: it sets up the layout and
/// the depth.
void call_on_init(lua_State* L, int self_idx, const char* factory) {
    initialize_control_visibility(L, check_control(L, self_idx));
    lua_pushstring(L, "OnInit");
    lua_gettable(L, self_idx); // metatable chain: class OnInit
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, self_idx);
        if (lua_pcall(L, 1, 0, 0) != 0) {
            spdlog::warn("{}: OnInit error: {}", factory, lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    } else {
        lua_pop(L, 1);
    }
}

/// The Create of the lazyvar.lua that import() has now, or nothing. Not a stored one: the
/// module keeps which variable is being computed to itself, so variables of two copies of it do
/// not see each other change.
static bool push_live_lazyvar_create(lua_State* L) {
    lua_pushstring(L, "__modules");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (lua_istable(L, -1)) {
        lua_pushstring(L, "/lua/lazyvar.lua");
        lua_rawget(L, -2);
        if (lua_istable(L, -1)) {
            lua_pushstring(L, "Create");
            lua_rawget(L, -2);
            if (lua_isfunction(L, -1)) {
                lua_remove(L, -2); // module table
                lua_remove(L, -2); // __modules
                return true;
            }
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return false;
}

/// self[name] = LazyVar.Create(0).
void create_lazyvar(lua_State* L, int self_idx, const char* name) {
    if (self_idx < 0) self_idx = lua_gettop(L) + self_idx + 1;

    // The present one, else the one from the start (see above).
    if (!push_live_lazyvar_create(L)) {
        lua_pushstring(L, "__osc_lazyvar_create");
        lua_rawget(L, LUA_REGISTRYINDEX);
    }
    if (lua_isfunction(L, -1)) {
        lua_pushnumber(L, 0);
        lua_call(L, 1, 1); // returns LazyVar table
    } else {
        lua_pop(L, 1);
        // Before lazyvar.lua is loaded: a table that can be called.
        lua_newtable(L);
        lua_pushnumber(L, 0);
        lua_rawseti(L, -2, 1);
        lua_newtable(L);                       // metatable
        lua_pushstring(L, "__call");
        lua_pushcfunction(L, [](lua_State* S) -> int {
            lua_rawgeti(S, 1, 1);              // self[1]
            return 1;
        });
        lua_rawset(L, -3);
        lua_setmetatable(L, -2);
    }
    lua_pushstring(L, name);
    lua_pushvalue(L, -2); // dup LazyVar
    lua_rawset(L, self_idx);
    lua_pop(L, 1); // pop LazyVar

    // Nothing is computed yet: the depth is set by the control's OnInit.
}

static int l_InternalCreateGroup(lua_State* L) {
    auto* reg = get_ui_registry(L);
    if (!reg) return luaL_error(L, "InternalCreateGroup: no UIControlRegistry");

    if (!lua_istable(L, 1))
        return luaL_error(L, "InternalCreateGroup: arg 1 must be self table");

    u32 id = reg->create();
    auto* ctrl = reg->get(id);
    if (!ctrl) return luaL_error(L, "InternalCreateGroup: failed to create control");

    lua_pushvalue(L, 1);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    ctrl->set_lua_table_ref(ref);

    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, ctrl);
    lua_rawset(L, 1);

    if (lua_istable(L, 2)) {
        auto* parent = check_control(L, 2);
        if (parent) ctrl->set_parent(parent);
    }

    create_lazyvar(L, 1, "Left");
    create_lazyvar(L, 1, "Top");
    create_lazyvar(L, 1, "Right");
    create_lazyvar(L, 1, "Bottom");
    create_lazyvar(L, 1, "Width");
    create_lazyvar(L, 1, "Height");
    create_lazyvar(L, 1, "Depth");

    call_on_init(L, 1, "InternalCreateGroup");

    spdlog::debug("InternalCreateGroup: control #{}", id);
    return 0;
}

static int l_InternalCreateFrame(lua_State* L) {
    auto* reg = get_ui_registry(L);
    if (!reg) return luaL_error(L, "InternalCreateFrame: no UIControlRegistry");

    if (!lua_istable(L, 1))
        return luaL_error(L, "InternalCreateFrame: arg 1 must be self table");

    u32 id = reg->create();
    auto* ctrl = reg->get(id);
    if (!ctrl) return luaL_error(L, "InternalCreateFrame: failed to create control");

    lua_pushvalue(L, 1);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    ctrl->set_lua_table_ref(ref);

    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, ctrl);
    lua_rawset(L, 1);

    create_lazyvar(L, 1, "Left");
    create_lazyvar(L, 1, "Top");
    create_lazyvar(L, 1, "Right");
    create_lazyvar(L, 1, "Bottom");
    create_lazyvar(L, 1, "Width");
    create_lazyvar(L, 1, "Height");
    create_lazyvar(L, 1, "Depth");

    call_on_init(L, 1, "InternalCreateFrame");

    spdlog::debug("InternalCreateFrame: control #{}", id);
    return 0;
}

static int l_InternalCreateBitmap(lua_State* L) {
    auto* reg = get_ui_registry(L);
    if (!reg) return luaL_error(L, "InternalCreateBitmap: no UIControlRegistry");

    if (!lua_istable(L, 1))
        return luaL_error(L, "InternalCreateBitmap: arg 1 must be self table");

    u32 id = reg->create();
    auto* ctrl = reg->get(id);
    if (!ctrl) return luaL_error(L, "InternalCreateBitmap: failed to create control");

    // Nothing to be seen until it gets a picture or a color, as in retail.

    lua_pushvalue(L, 1);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    ctrl->set_lua_table_ref(ref);

    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, ctrl);
    lua_rawset(L, 1);

    if (lua_istable(L, 2)) {
        auto* parent = check_control(L, 2);
        if (parent) ctrl->set_parent(parent);
    }

    create_lazyvar(L, 1, "Left");
    create_lazyvar(L, 1, "Top");
    create_lazyvar(L, 1, "Right");
    create_lazyvar(L, 1, "Bottom");
    create_lazyvar(L, 1, "Width");
    create_lazyvar(L, 1, "Height");
    create_lazyvar(L, 1, "Depth");
    // Two more that a bitmap has (exe 0x00786ee0).
    create_lazyvar(L, 1, "BitmapWidth");
    create_lazyvar(L, 1, "BitmapHeight");

    call_on_init(L, 1, "InternalCreateBitmap");

    spdlog::debug("InternalCreateBitmap: control #{}", id);
    return 0;
}

static int l_InternalCreateText(lua_State* L) {
    auto* reg = get_ui_registry(L);
    if (!reg) return luaL_error(L, "InternalCreateText: no UIControlRegistry");

    if (!lua_istable(L, 1))
        return luaL_error(L, "InternalCreateText: arg 1 must be self table");

    u32 id = reg->create();
    auto* ctrl = reg->get(id);
    if (!ctrl) return luaL_error(L, "InternalCreateText: failed to create control");

    lua_pushvalue(L, 1);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    ctrl->set_lua_table_ref(ref);

    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, ctrl);
    lua_rawset(L, 1);

    if (lua_istable(L, 2)) {
        auto* parent = check_control(L, 2);
        if (parent) ctrl->set_parent(parent);
    }

    create_lazyvar(L, 1, "Left");
    create_lazyvar(L, 1, "Top");
    create_lazyvar(L, 1, "Right");
    create_lazyvar(L, 1, "Bottom");
    create_lazyvar(L, 1, "Width");
    create_lazyvar(L, 1, "Height");
    create_lazyvar(L, 1, "Depth");

    create_lazyvar(L, 1, "FontAscent");
    create_lazyvar(L, 1, "FontDescent");
    create_lazyvar(L, 1, "FontExternalLeading");
    create_lazyvar(L, 1, "TextAdvance");

    update_font_metrics(ctrl);
    update_text_advance(ctrl);
    push_font_lazyvars(L, 1, ctrl);

    call_on_init(L, 1, "InternalCreateText");

    spdlog::debug("InternalCreateText: control #{}", id);
    return 0;
}

static int l_InternalCreateEdit(lua_State* L) {
    auto* reg = get_ui_registry(L);
    if (!reg) return luaL_error(L, "InternalCreateEdit: no UIControlRegistry");

    if (!lua_istable(L, 1))
        return luaL_error(L, "InternalCreateEdit: arg 1 must be self table");

    u32 id = reg->create();
    auto* ctrl = reg->get(id);
    if (!ctrl) return luaL_error(L, "InternalCreateEdit: failed to create control");
    ui::edit::construct(*ctrl);

    lua_pushvalue(L, 1);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    ctrl->set_lua_table_ref(ref);

    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, ctrl);
    lua_rawset(L, 1);

    if (lua_istable(L, 2)) {
        auto* parent = check_control(L, 2);
        if (parent) ctrl->set_parent(parent);
    }

    create_lazyvar(L, 1, "Left");
    create_lazyvar(L, 1, "Top");
    create_lazyvar(L, 1, "Right");
    create_lazyvar(L, 1, "Bottom");
    create_lazyvar(L, 1, "Width");
    create_lazyvar(L, 1, "Height");
    create_lazyvar(L, 1, "Depth");

    call_on_init(L, 1, "InternalCreateEdit");

    spdlog::debug("InternalCreateEdit: control #{}", id);
    return 0;
}

static int l_InternalCreateItemList(lua_State* L) {
    auto* reg = get_ui_registry(L);
    if (!reg) return luaL_error(L, "InternalCreateItemList: no UIControlRegistry");

    if (!lua_istable(L, 1))
        return luaL_error(L, "InternalCreateItemList: arg 1 must be self table");

    u32 id = reg->create();
    auto* ctrl = reg->get(id);
    if (!ctrl) return luaL_error(L, "InternalCreateItemList: failed to create control");
    ctrl->set_control_type(ui::UIControl::ControlType::ItemList);

    lua_pushvalue(L, 1);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    ctrl->set_lua_table_ref(ref);

    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, ctrl);
    lua_rawset(L, 1);

    if (lua_istable(L, 2)) {
        auto* parent = check_control(L, 2);
        if (parent) ctrl->set_parent(parent);
    }

    create_lazyvar(L, 1, "Left");
    create_lazyvar(L, 1, "Top");
    create_lazyvar(L, 1, "Right");
    create_lazyvar(L, 1, "Bottom");
    create_lazyvar(L, 1, "Width");
    create_lazyvar(L, 1, "Height");
    create_lazyvar(L, 1, "Depth");

    call_on_init(L, 1, "InternalCreateItemList");

    spdlog::debug("InternalCreateItemList: control #{}", id);
    return 0;
}

static int l_InternalCreateScrollbar(lua_State* L) {
    auto* reg = get_ui_registry(L);
    if (!reg) return luaL_error(L, "InternalCreateScrollbar: no UIControlRegistry");

    if (!lua_istable(L, 1))
        return luaL_error(L, "InternalCreateScrollbar: arg 1 must be self table");

    u32 id = reg->create();
    auto* ctrl = reg->get(id);
    if (!ctrl) return luaL_error(L, "InternalCreateScrollbar: failed to create control");
    ctrl->set_control_type(ui::UIControl::ControlType::Scrollbar);

    lua_pushvalue(L, 1);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    ctrl->set_lua_table_ref(ref);

    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, ctrl);
    lua_rawset(L, 1);

    if (lua_istable(L, 2)) {
        auto* parent = check_control(L, 2);
        if (parent) ctrl->set_parent(parent);
    }

    if (lua_type(L, 3) == LUA_TSTRING)
        ctrl->set_scroll_axis(lua_tostring(L, 3));

    create_lazyvar(L, 1, "Left");
    create_lazyvar(L, 1, "Top");
    create_lazyvar(L, 1, "Right");
    create_lazyvar(L, 1, "Bottom");
    create_lazyvar(L, 1, "Width");
    create_lazyvar(L, 1, "Height");
    create_lazyvar(L, 1, "Depth");

    call_on_init(L, 1, "InternalCreateScrollbar");

    spdlog::debug("InternalCreateScrollbar: control #{}", id);
    return 0;
}

/// GetTextureDimensions(filename, border = 1) -> width, height
static int l_GetTextureDimensions(lua_State* L) {
    if (lua_type(L, 1) != LUA_TSTRING) {
        lua_pushnil(L);
        lua_pushnil(L);
        return 2;
    }
    const i32 border = lua_type(L, 2) == LUA_TNUMBER
                           ? static_cast<i32>(lua_tonumber(L, 2)) : 1;
    if (const auto size = picture_dimensions(L, lua_tostring(L, 1), border)) {
        lua_pushnumber(L, size->first);
        lua_pushnumber(L, size->second);
    } else {
        lua_pushnil(L);
        lua_pushnil(L);
    }
    return 2;
}

/// InternalCreateLobby(class, protocol, port, maxConnections, name, uid, nat)
static int l_InternalCreateLobby(lua_State* L) {
    if (!lua_istable(L, 1))
        return luaL_error(L, "InternalCreateLobby: arg 1 must be class table");

    lua_settop(L, 7);
    lua_newtable(L);

    lua_newtable(L); // mt
    lua_pushstring(L, "__index");
    lua_pushvalue(L, 1); // class
    lua_rawset(L, -3);
    lua_setmetatable(L, -2);

    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, reinterpret_cast<void*>(static_cast<uintptr_t>(0x3)));
    lua_rawset(L, -3);

    if (lua_type(L, 5) == LUA_TSTRING) {
        lua_pushstring(L, kLobbyPlayerName);
        lua_pushvalue(L, 5);
        lua_rawset(L, -3);
    }

    spdlog::debug("InternalCreateLobby: created");
    return 1; // return instance
}

/// GetFrame(head): there is only head 0.
static int l_GetFrame(lua_State* L) {
    int head = static_cast<int>(luaL_optnumber(L, 1, 0));
    if (head != 0) { lua_pushnil(L); return 1; }
    lua_pushstring(L, "__osc_root_frame");
    lua_rawget(L, LUA_REGISTRYINDEX);
    return 1;
}

static int l_GetNumRootFrames(lua_State* L) {
    lua_pushnumber(L, 1);
    return 1;
}

static int l_SetCursor(lua_State* L) {
    lua_pushstring(L, "__osc_active_cursor");
    lua_pushvalue(L, 1);
    lua_rawset(L, LUA_REGISTRYINDEX);
    return 0;
}

static int l_GetCursor(lua_State* L) {
    lua_pushstring(L, "__osc_active_cursor");
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (lua_isnil(L, -1)) {
        // No cursor yet: a table with the same methods as a real one, the engine's and those of
        // the scripts' own class.
        lua_pop(L, 1);
        lua_newtable(L);
        static const char* kNoOpMethods[] = {
            "Hide", "Show", "SetNewTexture", "ResetToDefault", "SetDefaultTexture",
            "SetTexture", "Reset", // the scripts'
        };
        for (const char* m : kNoOpMethods) {
            lua_pushstring(L, m);
            lua_pushcfunction(L, [](lua_State*) -> int { return 0; });
            lua_rawset(L, -3);
        }
    }
    return 1;
}

/// The place under the mouse, brought up to date for this frame; see
/// UIControlRegistry::WorldCursor. Raises an error without a match, as retail does (exe
/// 0x008487ca).
static ui::UIControlRegistry::WorldCursor& current_world_cursor(lua_State* L) {
    static ui::UIControlRegistry::WorldCursor none;
    auto* reg = get_ui_registry(L);
    if (!reg || !get_sim(L)) {
        luaL_error(L, "there is no match yet");
        return none; // not reached
    }
    auto& cursor = reg->world_cursor();
    if (auto* wv = static_cast<ui::WorldView*>(cursor.view)) {
        if (auto* r = get_renderer(L))
            wv->set_viewport(r->ui_width(), r->ui_height());
        f32 x = 0, y = 0, z = 0;
        if (ui::place_under_mouse(L, *get_sim(L), *wv, cursor.screen_x, cursor.screen_y, x, y,
                                  z)) {
            cursor.world_x = x;
            cursor.world_y = y;
            cursor.world_z = z;
        }
    }
    return cursor;
}

/// vector GetMouseWorldPos(): the ground under the mouse.
static int l_GetMouseWorldPos(lua_State* L) {
    const auto& c = current_world_cursor(L);
    push_vector3(L, {c.world_x, c.world_y, c.world_z});
    return 1;
}

/// vector GetMouseScreenPos(): the same mouse in frame coordinates, a Vector2
/// (EXE 0x8488e0 builds it with the two-component constructor 0x4d67e0).
static int l_GetMouseScreenPos(lua_State* L) {
    const auto& c = current_world_cursor(L);
    push_vector2(L, c.screen_x, c.screen_y);
    return 1;
}

struct MohoClassDef {
    const char* name;
    const MethodEntry* methods;
    const char*
        base; // Name of base class (array entry [1]), or nullptr
};

/// Checks the number of arguments as retail does.
static int checked_method_dispatch(lua_State* L) {
    const auto* method = static_cast<const MethodEntry*>(
        lua_touserdata(L, lua_upvalueindex(1)));
    if (!method || !method->func) return 0;

    const int count = lua_gettop(L);
    const bool accepted = count >= 0 && count < 64 &&
        (method->retail_arity_mask & (u64{1} << count)) != 0;
    if (!accepted) {
        std::string expected;
        for (int i = 0; i < 64; ++i) {
            if ((method->retail_arity_mask & (u64{1} << i)) == 0) continue;
            if (!expected.empty()) expected += ", ";
            expected += std::to_string(i - 1); // explicit args, exclude self
        }
        return luaL_error(L,
            "%s takes this many arguments: %s. It got %d.",
            method->name, expected.c_str(), count - 1);
    }
    return method->func(L);
}

static void push_method_function(lua_State* L, const MethodEntry* method,
                                 const char* qualified_name) {
    if (method->retail_arity_mask == 0) {
        lua_pushcfunction(L, method->func);
        return;
    }
    lua_pushlightuserdata(L, const_cast<MethodEntry*>(method));
    // The name, for the profiler: all checked methods share this one function.
    lua_pushfstring(L, "OSC_BINDING:%s", qualified_name);
    lua_pushcclosure(L, checked_method_dispatch, 2);
}

/// ScriptTask:GetUnit() -> the unit that carries the task out.
static int script_task_GetUnit(lua_State* L) {
    const auto* unit = check_unit(L);
    if (unit && unit->lua_table_ref() >= 0)
        lua_rawgeti(L, LUA_REGISTRYINDEX, unit->lua_table_ref());
    else
        lua_pushnil(L);
    return 1;
}

/// ScriptTask:SetAIResult(result). Retail's queue asks for it when the order
/// ends: a failed attack or patrol is not repeated. A Script order is done with
/// either way (exe 0x00598e80), so there is nothing to keep.
static int script_task_SetAIResult(lua_State*) { return 0; }

static const MethodEntry script_task_methods[] = {
    {"GetUnit", script_task_GetUnit},
    {"SetAIResult", script_task_SetAIResult},
    {nullptr, nullptr},
};

// clang-format off
static const MohoClassDef moho_classes[] = {
    {"entity_methods",          entity_methods,          nullptr},
    {"manipulator_methods",     manipulator_methods,     nullptr},
    {"weapon_methods",          weapon_methods,          nullptr},
    {"blip_methods",            blip_methods,            nullptr},
    {"aibrain_methods",         aibrain_methods,         nullptr},
    {"platoon_methods",         platoon_methods,         nullptr},
    {"navigator_methods",       navigator_methods,       nullptr},
    {"aipersonality_methods",   aipersonality_methods,   nullptr},
    {"CAiAttackerImpl_methods", empty_methods,           nullptr},
    {"ScriptTask_Methods",      script_task_methods,     nullptr},
    {"sound_methods",           empty_methods,           nullptr},
    {"CDamage",                 empty_methods,           nullptr},
    {"CDecalHandle",            decal_handle_methods,    nullptr},
    {"EconomyEvent",            empty_methods,           nullptr},
    {"EntityCategory",          entity_category_methods, nullptr},
    {"CPrefetchSet",            empty_methods,           nullptr},
    {"MotorFallDown",           motor_fall_down_methods, nullptr},
    {"PathDebugger_methods",    empty_methods,           nullptr},

    {"unit_methods",            unit_methods,           "entity_methods"},
    {"projectile_methods",      projectile_methods,     "entity_methods"},
    {"prop_methods",            prop_methods,           "entity_methods"},
    {"shield_methods",          shield_methods,         "entity_methods"},
    {"CollisionBeamEntity",     collision_beam_methods, "entity_methods"},

    {"IEffect",                 ieffect_methods,         nullptr},

    {"AimManipulator",          aim_manipulator_methods,        "manipulator_methods"},
    {"AnimationManipulator",    animation_manipulator_methods,  "manipulator_methods"},
    {"BuilderArmManipulator",   builder_arm_methods,            "manipulator_methods"},
    {"RotateManipulator",       rotate_manipulator_methods,     "manipulator_methods"},
    {"SlideManipulator",        slide_manipulator_methods,      "manipulator_methods"},
    {"SlaveManipulator",        empty_methods,                  "manipulator_methods"},
    {"ThrustManipulator",       thrust_manipulator_methods,     "manipulator_methods"},
    {"BoneEntityManipulator",   empty_methods,                  "manipulator_methods"},
    {"StorageManipulator",      empty_methods,                  "manipulator_methods"},
    {"FootPlantManipulator",    empty_methods,                  "manipulator_methods"},
    {"CollisionManipulator",    collision_manipulator_methods,   "manipulator_methods"},

    // No base class here: ClassUI(moho.xxx_methods, Control) of the scripts does that, and
    // would fail as ambiguous if both had a method.
    {"control_methods",         ui_control_methods, nullptr},
    {"group_methods",           ui_group_methods,  nullptr},
    {"frame_methods",           ui_frame_methods,  nullptr},
    {"bitmap_methods",          ui_bitmap_methods,  nullptr},
    {"border_methods",          ui_border_methods,  nullptr},
    {"cursor_methods",          ui_cursor_methods,  nullptr},
    {"discovery_service_methods", ui_discovery_methods, nullptr},
    // Empty, but it has to be there: lobbyComm.lua makes a class of it.
    {"steam_discovery_service_methods", empty_methods, nullptr},
    {"dragger_methods",         ui_dragger_methods,  nullptr},
    {"edit_methods",            ui_edit_methods,  nullptr},
    {"histogram_methods",       ui_histogram_methods,  nullptr},
    {"item_list_methods",       ui_item_list_methods,  nullptr},
    {"lobby_methods",           ui_lobby_methods,  nullptr},
    {"mesh_methods",            empty_methods,  nullptr},
    {"movie_methods",           ui_movie_methods,  nullptr},
    {"ui_map_preview_methods",  ui_map_preview_methods, nullptr},
    {"scrollbar_methods",       ui_scrollbar_methods,  nullptr},
    {"text_methods",            ui_text_methods,  nullptr},
    {"UIWorldView",             ui_worldview_methods,  nullptr},
    {"camera_methods",          camera_methods,  nullptr},
    {"userDecal_methods",       user_decal_methods,  nullptr},
    {"WldUIProvider_methods",   ui_wlduiprovider_methods,  nullptr},
    {"world_mesh_methods",      ui_world_mesh_methods,  nullptr},

    {nullptr, nullptr, nullptr}, // sentinel
};
// clang-format on

/// GetMovieDuration(file) -> seconds, and 0 for a film that is missing or damaged (exe
/// 0x0087a910). The missions name 32 that were never shipped, and show another instead.
static int l_GetMovieDuration(lua_State* L) {
    const char* path = luaL_checkstring(L, 1);
    const auto* vfs = LuaState::get_vfs(L);
    const auto film = vfs ? vfs->read_file(path) : std::nullopt;
    if (!film) spdlog::warn("GetMovieDuration: no film '{}'", path);
    lua_pushnumber(L, film ? video::sfd_seconds(reinterpret_cast<const u8*>(film->data()), film->size()) : 0.0);
    return 1;
}

void register_moho_bindings(LuaState& state, sim::SimState& sim) {
    lua_pushstring(state.raw(), "osc_sim_state");
    lua_pushlightuserdata(state.raw(), &sim);
    lua_rawset(state.raw(), LUA_REGISTRYINDEX);
    register_moho_bindings(state);
}

void register_moho_bindings(LuaState& state) {
    // Here because FAF has one of them in both states.
    register_faf_extensions(state);

    // Both in both states: aibrain.lua and ScenarioFramework.lua call them.
    state.register_function("GetCueBank", l_GetCueBank);
    state.register_function("GetMovieDuration", l_GetMovieDuration);

    lua_State* L = state.raw();

    lua_newtable(L);

    // First those without a base class.
    for (const auto* def = moho_classes; def->name != nullptr; def++) {
        if (def->base != nullptr) continue; // skip derived classes in first pass

        lua_pushstring(L, def->name);
        lua_newtable(L);

        for (const auto* m = def->methods; m->name != nullptr; m++) {
            const std::string qualified_name =
                std::string(def->name) + ":" + m->name;
            note_cfunction_name(m->func, qualified_name.c_str());
            lua_pushstring(L, m->name);
            push_method_function(L, m, qualified_name.c_str());
            lua_rawset(L, -3);
        }

        lua_rawset(L, -3); // moho[name] = class_table
    }

    // Then those with one, which is [1] of the table.
    for (const auto* def = moho_classes; def->name != nullptr; def++) {
        if (def->base == nullptr) continue; // skip base classes

        lua_pushstring(L, def->name);
        lua_newtable(L);

        lua_pushstring(L, def->base);
        lua_rawget(L, -4); // get moho[base_name]
        lua_rawseti(L, -2, 1);

        for (const auto* m = def->methods; m->name != nullptr; m++) {
            const std::string qualified_name =
                std::string(def->name) + ":" + m->name;
            note_cfunction_name(m->func, qualified_name.c_str());
            lua_pushstring(L, m->name);
            push_method_function(L, m, qualified_name.c_str());
            lua_rawset(L, -3);
        }

        lua_rawset(L, -3); // moho[name] = class_table
    }

    lua_setglobal(L, "moho"); // set the moho global

    spdlog::info("Registered moho bindings");
}

void register_front_end_fallback_bindings(LuaState& state) {
    lua_State* L = state.raw();

    // The shared functions, so that --dump-stubs can tell what each one answers.
    auto set_stub = [&](const char* name) {
        if (global_is_defined(L, name)) return;
        lua_pushstring(L, name);
        lua_pushcfunction(L, lua_stubs::noop);
        lua_rawset(L, LUA_GLOBALSINDEX);
    };
    auto set_str = [&](const char* name, const char* val) {
        if (global_is_defined(L, name)) return;
        lua_pushstring(L, name);
        lua_pushstring(L, val);
        lua_rawset(L, LUA_GLOBALSINDEX);
    };
    auto set_bool_fn = [&](const char* name, bool val) {
        if (global_is_defined(L, name)) return;
        lua_pushstring(L, name);
        lua_pushcfunction(L, val ? lua_stubs::return_true
                                 : lua_stubs::return_false);
        lua_rawset(L, LUA_GLOBALSINDEX);
    };
    set_str("__language", "us");
    // What has a real function is registered before this; these are the rest.
    set_stub("RenderOverlayEconomy");   // econ overlay toggle
    set_stub("RenderOverlayMilitary");  // military overlay toggle
    set_stub("RenderOverlayIntel");     // intel overlay toggle
    set_stub("ClearFrame");
    set_bool_fn("SessionIsObservingAllowed", false);
    // SessionIsGameOver has a real function.
    set_bool_fn("SessionIsBeingRecorded", false);
    // The sources of commands and GetAntiAliasingOptions have real functions.

    if (!global_is_defined(L, "__installedlanguages")) {
        lua_pushstring(L, "__installedlanguages");
        lua_newtable(L);
        lua_pushstring(L, "us");
        lua_rawseti(L, -2, 1);
        lua_rawset(L, LUA_GLOBALSINDEX);
    }
}

/// GetSelectedUnits(): nil when nothing is selected, not an empty table (exe 0x008c34da),
/// because the panels ask only whether they got something. The engine's own callers use the
/// other form.
static int l_selected_units_or_nil(lua_State* L) {
    l_GetSelectedUnits(L);
    if (luaL_getn(L, -1) == 0) lua_pushnil(L);
    return 1;
}

/// ConTextMatches(text): the commands and variables that begin with it.
static int l_ConTextMatches(lua_State* L) {
    const auto names = ui::console_names_starting(luaL_checkstring(L, 1));
    lua_newtable(L);
    for (size_t i = 0; i < names.size(); ++i) {
        lua_pushstring(L, names[i].c_str());
        lua_rawseti(L, -2, static_cast<int>(i) + 1);
    }
    return 1;
}

void register_ui_bindings(LuaState& state, ui::UIControlRegistry& registry) {
    // `categories`, for the interface's scripts too.
    setup_categories_global(state.raw());

    lua_State* L = state.raw();
    forget_chat(L);

    // The fonts come from this state's files, and from none if it has none; the files of the
    // last match may be gone.
    auto* vfs = LuaState::get_vfs(L);
    ui::FontMetricsProvider::instance().set_vfs(vfs);

    lua_pushstring(L, "osc_ui_registry");
    lua_pushlightuserdata(L, &registry);
    lua_rawset(L, LUA_REGISTRYINDEX);

    state.register_function("InternalCreateGroup", l_InternalCreateGroup);
    state.register_function("InternalCreateFrame", l_InternalCreateFrame);
    state.register_function("InternalCreateBitmap", l_InternalCreateBitmap);
    state.register_function("InternalCreateText", l_InternalCreateText);
    state.register_function("InternalCreateEdit", l_InternalCreateEdit);
    state.register_function("InternalCreateItemList", l_InternalCreateItemList);
    state.register_function("InternalCreateScrollbar", l_InternalCreateScrollbar);
    state.register_function("InternalCreateBorder", l_InternalCreateBorder);
    state.register_function("InternalCreateDragger", l_InternalCreateDragger);
    state.register_function("PostDragger", l_PostDragger);
    // The capture of input, see ui_chrome.cpp.
    state.register_function("AddInputCapture", l_AddInputCapture);
    state.register_function("RemoveInputCapture", l_RemoveInputCapture);
    state.register_function("GetInputCapture", l_GetInputCapture);
    state.register_function("AnyInputCapture", l_AnyInputCapture);
    state.register_function("_c_CreateCursor", l_c_CreateCursor);
    state.register_function("InternalCreateMovie", l_InternalCreateMovie);
    state.register_function("InternalCreateMapPreview", l_InternalCreateMapPreview);
    state.register_function("InternalCreateHistogram", l_InternalCreateHistogram);
    state.register_function("InternalCreateWorldMesh", l_InternalCreateWorldMesh);
    state.register_function("InternalCreateWldUIProvider", l_InternalCreateWldUIProvider);
    state.register_function("InternalCreateDiscoveryService", l_InternalCreateDiscoveryService);
    state.register_function("InternalStartSteamDiscoveryService", l_InternalStartSteamDiscoveryService);
    state.register_function("IsSignedInToSteam", l_IsSignedInToSteam);
    state.register_function("InternalCreateLobby", l_InternalCreateLobby);
    state.register_function("GetTextureDimensions", l_GetTextureDimensions);
    state.register_function("GetFrame", l_GetFrame);
    state.register_function("GetNumRootFrames", l_GetNumRootFrames);
    state.register_function("SetCursor", l_SetCursor);
    state.register_function("GetCursor", l_GetCursor);
    state.register_function("GetMouseWorldPos", l_GetMouseWorldPos);
    state.register_function("GetMouseScreenPos", l_GetMouseScreenPos);
    // A global with the view as its first argument.
    state.register_function("UnProject", l_UnProject);
    state.register_function("GetCamera", l_GetCamera);
    state.register_function("SyncPlayableRect", l_SyncPlayableRect);
    // Only the present FAF calls these.
    state.register_function("UI_DrawCircle", l_UI_DrawCircle);
    state.register_function("UI_DrawLine", l_UI_DrawLine);
    state.register_function("UI_DrawRect", l_UI_DrawRect);

    register_lan_ui_bindings(state);

    register_engine_stats(L);

    // LOC and LOCF are the scripts' own (Localization.lua).

    state.register_function("GetPreference", l_GetPreference);
    state.register_function("DebugFacilitiesEnabled", l_DebugFacilitiesEnabled);
    state.register_function("SetPreference", l_SetPreference);
    state.register_function("SavePreferences", l_SavePreferences);

    state.register_function("ForkThread", l_ui_ForkThread);
    state.register_function("KillThread", l_ui_KillThread);
    // WaitSeconds is the scripts' own (userInit.lua) and goes by the clock.
    // For the music (UserMusic.lua).
    state.register_function("WaitFor", l_ui_WaitFor);
    // A script of FAF reads the name when it is loaded.
    state.register_function("OpenURL", l_OpenURL);

    state.register_function("GetSelectedUnits", l_selected_units_or_nil);
    state.register_function("GetValidAttackingUnits", l_GetValidAttackingUnits);
    state.register_function("_c_CreateDecal", l_c_CreateDecal);
    state.register_function("GetArmyAvatars", l_GetArmyAvatars);
    state.register_function("GetIdleEngineers", l_GetIdleEngineers);
    state.register_function("GetIdleFactories", l_GetIdleFactories);
    state.register_function("GetAssistingUnitsList", l_GetAssistingUnitsList);
    state.register_function("GetIsPaused", l_GetIsPaused);
    state.register_function("SetPaused", l_SetPaused);
    state.register_function("GetIsAutoMode", l_GetIsAutoMode);
    state.register_function("SetAutoMode", l_SetAutoMode);
    state.register_function("GetScriptBit", l_GetScriptBit);
    state.register_function("ToggleScriptBit", l_ToggleScriptBit);
    state.register_function("GetIsAutoSurfaceMode", l_GetIsAutoSurfaceMode);
    state.register_function("GetIsSubmerged", l_GetIsSubmerged);
    state.register_function("IssueDockCommand", l_IssueDockCommand);
    state.register_function("SetAutoSurfaceMode", l_SetAutoSurfaceMode);
    state.register_function("SelectUnits", l_SelectUnits);
    state.register_function("AddSelectUnits", l_AddSelectUnits);
    // The icons of idle units.
    state.register_function("UISelectionByCategory", l_UISelectionByCategory);
    state.register_function("UISelectAndZoomTo", l_UISelectAndZoomTo);
    state.register_function("GetFireState", l_GetFireState);
    state.register_function("SetFireState", l_SetFireState);
    // Not the method of a unit by the same name.
    state.register_function("ToggleFireState", l_ToggleFireState);
    state.register_function("ValidateUnitsList", l_ValidateUnitsList);

    // A second list of units, picked out of a transport.
    state.register_function("AddToSessionExtraSelectList",
                            l_AddToSessionExtraSelectList);
    state.register_function("RemoveFromSessionExtraSelectList",
                            l_RemoveFromSessionExtraSelectList);
    state.register_function("ClearSessionExtraSelectList",
                            l_ClearSessionExtraSelectList);
    state.register_function("SetFocusArmy", l_SetFocusArmy);
    ui::set_show_army(ask_focus_army); // the console's
    state.register_function("GetFocusArmy", l_GetFocusArmy);
    state.register_function("IsAlly", l_ui_IsAlly);
    state.register_function("IsEnemy", l_ui_IsEnemy);
    state.register_function("IsNeutral", l_ui_IsNeutral);

    state.register_function("SimCallback", l_SimCallback);

    state.register_function("GetUnitCommandData",          l_GetUnitCommandData);
    state.register_function("GetUnitCommandFromCommandCap", l_GetUnitCommandFromCommandCap);
    state.register_function("IssueUnitCommand",            l_IssueUnitCommand);
    state.register_function("IssueCommand",                l_IssueCommand);
    state.register_function("IssueBuildMobile",            l_IssueBuildMobile);
    state.register_function("IssueBlueprintCommand",       l_IssueBlueprintCommand);
    state.register_function("GetAttachedUnitsList",        l_GetAttachedUnitsList);

    state.register_function("ClearBuildTemplates",      l_ClearBuildTemplates);
    state.register_function("GetActiveBuildTemplate",   l_GetActiveBuildTemplate);
    state.register_function("SetActiveBuildTemplate",   l_SetActiveBuildTemplate);
    // For Shift-T.
    state.register_function("GenerateBuildTemplateFromSelection",
                            l_GenerateBuildTemplateFromSelection);
    state.register_function("AddCommandFeedbackBlip",   l_AddCommandFeedbackBlip);
    state.register_function("GetUnitById",              l_GetUnitById);
    state.register_function("IsKeyDown",                l_IsKeyDown);
    state.register_function("IN_AddKeyMapTable",        l_IN_AddKeyMapTable);
    state.register_function("IN_ClearKeyMap",           l_IN_ClearKeyMap);
    state.register_function("IN_RemoveKeyMapTable",     l_IN_RemoveKeyMapTable);
    state.register_function("UIZoomTo",                 l_UIZoomTo);

    state.register_function("EntityCategoryGetUnitList", l_ui_EntityCategoryGetUnitList);

    state.register_function("EntityCategoryFilterOut",  l_ui_EntityCategoryFilterOut);
    state.register_function("EntityCategoryFilterDown", l_ui_EntityCategoryFilterDown);
    state.register_function("EntityCategoryContains",   l_ui_EntityCategoryContains);

    state.register_function("SetCurrentFactoryForQueueDisplay",   l_SetCurrentFactoryForQueueDisplay);
    state.register_function("ClearCurrentFactoryForQueueDisplay", l_ClearCurrentFactoryForQueueDisplay);
    state.register_function("DecreaseBuildCountInQueue",          l_DecreaseBuildCountInQueue);
    // A left click on an icon of the production queue.
    state.register_function("IncreaseBuildCountInQueue",          l_IncreaseBuildCountInQueue);

    state.register_function("GetRolloverInfo", l_GetRolloverInfo);
    state.register_function("GetHighlightCommand", l_GetHighlightCommand);

    state.register_function("GetGameTimeSeconds", l_ui_GetGameTimeSeconds);
    state.register_function("GameTime", l_ui_GameTime);
    state.register_function("FormatTime", l_ui_FormatTime);
    state.register_function("GameTick", l_ui_GameTick);
    state.register_function("GetGameTime", l_GetGameTime);
    state.register_function("GetSimRate", l_GetSimRate);
    state.register_function("CurrentTime", l_CurrentTime);
    state.register_function("GetSystemTimeSeconds", l_GetSystemTimeSeconds);

    state.register_function("SessionGetScenarioInfo", l_ui_SessionGetScenarioInfo);

    state.register_function("SetGameSpeed", l_SetGameSpeed);
    state.register_function("GetGameSpeed", l_GetGameSpeed);
    state.register_function("ConExecute", l_ConExecute);
    state.register_function("ConExecuteSave", l_ConExecuteSave);
    state.register_function("ConTextMatches", l_ConTextMatches);
    state.register_function("SessionRequestPause", l_SessionRequestPause);
    state.register_function("SessionResume", l_SessionResume);
    // FAF's scripts ask for it before they pause or go on.
    state.register_function("SessionIsPaused", l_SessionIsPaused);

    state.register_function("GetArmyScore", l_GetArmyScore);
    state.register_function("IsObserver", l_IsObserver);

    state.register_function("ExitGame", l_ExitGame);
    state.register_function("ExitApplication", l_ExitApplication);

    state.register_function("GetFrontEndData", l_GetFrontEndData);
    state.register_function("SetFrontEndData", l_SetFrontEndData);

    state.register_function("HasCommandLineArg", l_HasCommandLineArg);

    // GetCommandLineArg(name, count) -> the `count` values after it, or nil.
    state.register_function("GetCommandLineArg", [](lua_State* L) -> int {
        lua_pushnil(L); // no FA-style command line args in our engine
        return 1;
    });

    // One function for both states, for 3 and for 5 arguments.
    state.register_function("MATH_Lerp", l_MATH_Lerp);

    // Returns the table as it is.
    state.register_function("Sound", [](lua_State* L) -> int {
        lua_pushvalue(L, 1);
        return 1;
    });

    state.register_function("PlaySound", l_PlaySound);
    state.register_function("StopSound", l_StopSound);
    state.register_function("PlayVoice", l_PlayVoice);
    state.register_function("PauseSound", l_PauseSound);
    state.register_function("SetVolume", l_SetVolume);
    state.register_function("GetAntiAliasingOptions", l_GetAntiAliasingOptions);
    state.register_function("GetVolume", l_GetVolume);
    state.register_function("PauseVoice", l_PauseVoice);
    state.register_function("EnableWorldSounds", l_EnableWorldSounds);
    // The score screen calls it.
    state.register_function("StopAllSounds", l_StopAllSounds);

    // FAF's, for the interface only.
    state.register_function("SetInvertMidMouseButton", l_SetInvertMidMouseButton);

    // bindings/ui_special_files.cpp
    state.register_function("GetSpecialFiles", l_GetSpecialFiles);
    state.register_function("GetSpecialFileInfo", l_GetSpecialFileInfo);
    state.register_function("GetSpecialFilePath", l_GetSpecialFilePath);
    state.register_function("RemoveSpecialFile", l_RemoveSpecialFile);
    state.register_function("RemoveProfileDirectories", l_RemoveProfileDirectories);
    state.register_function("InternalSaveGame", l_InternalSaveGame);
    state.register_function("LoadSavedGame", l_LoadSavedGame);
    state.register_function("LaunchReplaySession", l_LaunchReplaySession);
    state.register_function("CopyCurrentReplay", l_CopyCurrentReplay);

    // IsDestroyed(control): also asks whether the control is destroyed.
    state.register_function("IsDestroyed", [](lua_State* L) -> int {
        if (!lua_istable(L, 1)) {
            lua_pushboolean(L, 1);
            return 1;
        }
        // Scripts ask it about units, too.
        if (handle_entity_id(L, 1) != 0) {
            lua_pushboolean(L, user_unit_is_gone(L));
            return 1;
        }
        auto* c = check_control(L, 1);
        if (!c) {
            lua_pushboolean(L, 1);
            return 1;
        }
        lua_pushboolean(L, c->destroyed() ? 1 : 0);
        return 1;
    });
    // For sounds that are prepared first and started later; films use all three.
    state.register_function("SoundIsPrepared", l_SoundIsPrepared);
    state.register_function("StartSound", l_StartSound);
    // Which language is spoken, see SoundManager::set_language().
    state.register_function("AudioSetLanguage", l_AudioSetLanguage);
    state.register_function("HasLocalizedVO", l_HasLocalizedVO);
    // The score screen calls it.
    state.register_function("DisableWorldSounds", l_DisableWorldSounds);

    {
        lua_pushstring(L, "Prefs");
        lua_newtable(L);
        lua_pushstring(L, "GetFromCurrentProfile");
        lua_pushcfunction(L, l_GetFromCurrentProfile);
        lua_rawset(L, -3);
        lua_pushstring(L, "SetToCurrentProfile");
        lua_pushcfunction(L, l_SetToCurrentProfile);
        lua_rawset(L, -3);
        lua_rawset(L, LUA_GLOBALSINDEX);
    }

    // A function of the engine in retail as well.
    state.register_function("RestartSession", l_RestartSession);
    state.register_function("SessionCanRestart", l_SessionCanRestart);

    state.register_function("SessionSendChatMessage", l_SessionSendChatMessage);
    state.register_function("GetSessionClients", l_GetSessionClients);
    state.register_function("GetArmiesTable", l_GetArmiesTable);
    // In both states, as in retail.
    state.register_function("VDist2", l_VDist2);
    state.register_function("VDist2Sq", l_VDist2Sq);
    state.register_function("VDist3", l_VDist3);
    state.register_function("VDist3Sq", l_VDist3Sq);
    // The rest of the vector maths: a script of FAF names VDiff when it is loaded.
    state.register_function("VAdd", l_VAdd);
    state.register_function("VDiff", l_VDiff);
    state.register_function("VDot", l_VDot);
    state.register_function("VMult", l_VMult);
    state.register_function("VPerpDot", l_VPerpDot);
    state.register_function("SessionGetLocalCommandSource",
                            l_SessionGetLocalCommandSource);
    state.register_function("SessionGetCommandSourceNames",
                            l_SessionGetCommandSourceNames);

    state.register_function("GetCurrentUIState", l_GetCurrentUIState);
    state.register_function("SessionIsActive", l_SessionIsActive);
    state.register_function("SessionIsGameOver", l_SessionIsGameOver);
    state.register_function("WorldIsLoading", l_WorldIsLoading);
    // For saving and the like.
    state.register_function("WorldIsPlaying", l_WorldIsPlaying);
    state.register_function("LaunchSinglePlayerSession", l_LaunchSinglePlayerSession);

    // Here and not among the fallbacks, so that those never answer.
    state.register_function("SessionIsMultiplayer", l_ui_SessionIsMultiplayer);
    state.register_function("SessionIsReplay", l_ui_SessionIsReplay);
    state.register_function("SessionEndGame", l_ui_SessionEndGame);
    state.register_function("GetOptions", l_ui_GetOptions);
    state.register_function("PrefetchSession", l_ui_PrefetchSession);
    state.register_function("GpgNetSend", l_ui_GpgNetSend);

    // Likewise.
    state.register_function("SetOverlayFilter", l_ui_SetOverlayFilter);
    state.register_function("SetOverlayFilters", l_ui_SetOverlayFilters);
    state.register_function("MapBorderAdd", l_ui_MapBorderAdd);
    state.register_function("MapBorderClear", l_ui_MapBorderClear);
    state.register_function("TeamColorMode", l_ui_TeamColorMode);

    // For states that have no module system yet.
    int top = lua_gettop(L);
    lua_pushstring(L, "import");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (lua_isfunction(L, -1)) {
        lua_pushstring(L, "/lua/lazyvar.lua");
        if (lua_pcall(L, 1, 1, 0) == 0 && lua_istable(L, -1)) {
            lua_pushstring(L, "Create");
            lua_rawget(L, -2);
            if (lua_isfunction(L, -1)) {
                lua_pushstring(L, "__osc_lazyvar_create");
                lua_pushvalue(L, -2);
                lua_rawset(L, LUA_REGISTRYINDEX);
                spdlog::info("Cached LazyVar.Create in registry");
                // A real cycle in a layout raises an error, as in retail.
            }
            lua_pop(L, 1); // Create function
        } else {
            if (lua_isstring(L, -1))
                spdlog::warn("LazyVar import failed: {}", lua_tostring(L, -1));
        }
    }
    lua_settop(L, top);

    // GetFrame(0).
    {
        u32 id = registry.create();
        auto* root_ctrl = registry.get(id);
        if (root_ctrl) {
            lua_newtable(L);

            lua_pushstring(L, "_c_object");
            lua_pushlightuserdata(L, root_ctrl);
            lua_rawset(L, -3);

            // Only until globalInit.lua has run; then bind_root_frame_class() gives it its real
            // class.
            lua_getglobal(L, "moho");
            if (lua_istable(L, -1)) {
                lua_pushstring(L, "frame_methods");
                lua_rawget(L, -2);
                if (lua_istable(L, -1)) {
                    lua_newtable(L); // mt
                    lua_pushstring(L, "__index");
                    lua_pushvalue(L, -3); // frame_methods
                    lua_rawset(L, -3);    // mt.__index = frame_methods
                    lua_setmetatable(L, -4); // setmetatable(frame_table, mt)
                }
                lua_pop(L, 1); // frame_methods
            }
            lua_pop(L, 1); // moho

            lua_pushvalue(L, -1);
            int ref = luaL_ref(L, LUA_REGISTRYINDEX);
            root_ctrl->set_lua_table_ref(ref);
            root_ctrl->set_name("RootFrame");
            root_ctrl->set_frame();

            create_lazyvar(L, -1, "Left");
            create_lazyvar(L, -1, "Top");
            create_lazyvar(L, -1, "Right");
            create_lazyvar(L, -1, "Bottom");
            create_lazyvar(L, -1, "Width");
            create_lazyvar(L, -1, "Height");
            create_lazyvar(L, -1, "Depth");

            lua_pushstring(L, "__osc_root_frame");
            lua_pushvalue(L, -2);
            lua_rawset(L, LUA_REGISTRYINDEX);

            lua_pop(L, 1); // pop frame table

            spdlog::info("Created root frame (GetFrame(0)) as UIControl #{}", id);
        }
    }

    // CreatePrefetchSet(): an object that does nothing, since files are not read ahead here.
    state.register_function("CreatePrefetchSet", [](lua_State* L) -> int {
        lua_newtable(L);
        lua_pushstring(L, "Update");
        lua_pushcfunction(L, [](lua_State*) -> int { return 0; });
        lua_rawset(L, -3);
        return 1;
    });

    spdlog::info("Registered UI bindings ({} controls available)",
                 registry.count());
}

void bind_root_frame_class(LuaState& state) {
    if (auto error = scripts::run(state.raw(), scripts::game::root_frame)) {
        spdlog::error("Root frame class binding FAILED: {} — GetFrame(0) has no "
                      "Control methods, so every UIUtil.QuickDialog will raise", *error);
        return;
    }
    spdlog::info("Root frame re-classed as /lua/maui/frame.lua Frame");
}

} // namespace osc::lua
