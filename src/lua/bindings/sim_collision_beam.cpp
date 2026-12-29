/// CollisionBeamEntity: the beam of a weapon, which the weapon's script makes and drives. It
/// inherits Entity.
#include "lua/bindings/moho_internal.hpp"

#include "sim/collision_beam.hpp"
#include "sim/unit.hpp"
#include "sim/sim_state.hpp"
#include "sim/entity_registry.hpp"
#include "sim/weapon.hpp"
#include "blueprints/blueprint_store.hpp"

namespace osc::lua {

/// __init(self, spec), called when a script makes a beam. spec = {Weapon, BeamBone,
/// CollisionCheckInterval, OtherBone}
static int collision_beam_init(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) return 0;
    if (!lua_istable(L, 1)) return luaL_error(L, "CollisionBeamEntity.__init: self must be table");

    u32 launcher_id = 0;
    i32 army = 0;
    i32 weapon_index = -1;
    // The interval in ticks and the muzzle of this beam, as the script gives them, not from the
    // blueprint. A weapon makes one beam for each muzzle.
    i32 check_interval = -1;
    std::string muzzle_bone;
    if (lua_istable(L, 2)) {
        lua_pushstring(L, "CollisionCheckInterval");
        lua_rawget(L, 2);
        if (lua_isnumber(L, -1))
            check_interval = static_cast<i32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        lua_pushstring(L, "OtherBone");
        lua_rawget(L, 2);
        if (lua_isstring(L, -1)) muzzle_bone = lua_tostring(L, -1);
        lua_pop(L, 1);

        lua_pushstring(L, "Weapon");
        lua_rawget(L, 2);
        if (lua_istable(L, -1)) {
            int weapon_idx = lua_gettop(L); // absolute index of Weapon table
            // The index of the weapon and no pointer, which could outlive it.
            if (auto* w = check_weapon(L, weapon_idx)) weapon_index = w->weapon_index;
            lua_pushstring(L, "unit");
            lua_rawget(L, weapon_idx);
            if (lua_istable(L, -1)) {
                int unit_idx = lua_gettop(L); // absolute index of unit table
                auto* unit = check_entity(L, unit_idx);
                if (unit) {
                    launcher_id = unit->entity_id();
                    army = unit->army();
                }
            }
            lua_pop(L, 1); // pop unit
        }
        lua_pop(L, 1); // pop Weapon
    }

    auto& reg = sim->entity_registry();
    auto entity = std::make_unique<sim::Entity>();
    entity->set_collision_beam(true);
    entity->set_army(army);
    entity->set_beam_launcher_id(launcher_id);
    entity->set_beam_weapon_index(weapon_index);
    entity->set_beam_check_interval(check_interval);
    entity->set_beam_muzzle_bone(muzzle_bone);
    sim::give_beam_bones(*entity, 0);
    if (launcher_id) {
        auto* launcher = reg.find(launcher_id);
        if (launcher) entity->set_position(launcher->position());
    }

    u32 id = reg.register_entity(std::move(entity));
    auto* ent = reg.find(id);
    if (!ent) return luaL_error(L, "CollisionBeamEntity.__init: failed to register entity");

    lua_pushvalue(L, 1);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    ent->set_lua_table_ref(ref);

    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, ent);
    lua_rawset(L, 1);
    lua_pushstring(L, "_entity_id");
    lua_pushnumber(L, id);
    lua_rawset(L, 1);

    // Whoever makes the object calls its OnCreate: that makes the trash bag which OnImpact
    // needs.
    lua_pushstring(L, "OnCreate");
    lua_gettable(L, 1);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, 1); // self
        if (lua_pcall(L, 1, 0, 0) != 0) {
            spdlog::warn("CollisionBeam OnCreate error: {}", lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    } else {
        lua_pop(L, 1);
    }

    spdlog::debug("CollisionBeamEntity.__init: entity #{} army={} launcher={}",
                  id, army, launcher_id);
    return 0;
}

/// Calls OnEnable.
static int collision_beam_Enable(lua_State* L) {
    auto* ent = check_entity(L);
    if (!ent || !ent->is_collision_beam()) return 0;
    if (ent->beam_enabled()) return 0; // already enabled
    ent->set_beam_enabled(true);
    // The first cast comes at once (Moho 0x10258632).
    ent->set_beam_check_countdown(0);

    if (lua_istable(L, 1)) {
        lua_pushstring(L, "OnEnable");
        lua_gettable(L, 1); // the class's method, not one set on the instance
        if (lua_isfunction(L, -1)) {
            lua_pushvalue(L, 1); // self
            if (lua_pcall(L, 1, 0, 0) != 0) {
                spdlog::warn("CollisionBeam OnEnable error: {}",
                             lua_tostring(L, -1));
                lua_pop(L, 1);
            }
        } else {
            lua_pop(L, 1);
        }
    }
    return 0;
}

/// Calls OnDisable.
static int collision_beam_Disable(lua_State* L) {
    auto* ent = check_entity(L);
    if (!ent || !ent->is_collision_beam()) return 0;
    if (!ent->beam_enabled()) return 0; // already disabled
    ent->set_beam_enabled(false);

    if (lua_istable(L, 1)) {
        lua_pushstring(L, "OnDisable");
        lua_gettable(L, 1); // the class's method, not one set on the instance
        if (lua_isfunction(L, -1)) {
            lua_pushvalue(L, 1); // self
            if (lua_pcall(L, 1, 0, 0) != 0) {
                spdlog::warn("CollisionBeam OnDisable error: {}",
                             lua_tostring(L, -1));
                lua_pop(L, 1);
            }
        } else {
            lua_pop(L, 1);
        }
    }
    return 0;
}

/// IsEnabled() → bool
static int collision_beam_IsEnabled(lua_State* L) {
    auto* ent = check_entity(L);
    lua_pushboolean(L, (ent && ent->is_collision_beam() && ent->beam_enabled()) ? 1 : 0);
    return 1;
}

/// SetBeamFx(beamEmitter, bCollideOnStart)
static int collision_beam_SetBeamFx(lua_State* L) {
    auto* ent = check_entity(L);
    if (!ent || !ent->is_collision_beam()) return 0;

    if (lua_istable(L, 2)) {
        if (ent->beam_fx_ref() >= 0) {
            luaL_unref(L, LUA_REGISTRYINDEX, ent->beam_fx_ref());
        }
        lua_pushvalue(L, 2);
        int ref = luaL_ref(L, LUA_REGISTRYINDEX);
        ent->set_beam_fx_ref(ref);
    }

    // arg3 = checkCollision: cast at once, before this returns, so the emitter
    // has its length from the start. Left out, it means yes (Moho 0x10259311).
    auto* sim = get_sim(L);
    if (sim && (lua_gettop(L) < 3 || lua_toboolean(L, 3)))
        sim::cast_collision_beam(*ent, sim->entity_registry(), L,
                                 sim->terrain(), sim);
    return 0;
}

static int collision_beam_GetLauncher(lua_State* L) {
    auto* ent = check_entity(L);
    if (!ent || !ent->is_collision_beam() || ent->beam_launcher_id() == 0) {
        lua_pushnil(L);
        return 1;
    }
    auto* sim = get_sim(L);
    if (!sim) { lua_pushnil(L); return 1; }
    auto* launcher = sim->entity_registry().find(ent->beam_launcher_id());
    if (!launcher || launcher->lua_table_ref() < 0) {
        lua_pushnil(L);
        return 1;
    }
    lua_rawgeti(L, LUA_REGISTRYINDEX, launcher->lua_table_ref());
    return 1;
}

const MethodEntry collision_beam_methods[] = {
    {"__init",                  collision_beam_init},
    {"Enable",                  collision_beam_Enable},
    {"Disable",                 collision_beam_Disable},
    {"IsEnabled",               collision_beam_IsEnabled},
    {"SetBeamFx",               collision_beam_SetBeamFx},
    {"GetLauncher",             collision_beam_GetLauncher},
    // It inherits these two (the exe registers no others for a beam).
    {"Destroy",                 entity_Destroy},
    {"BeenDestroyed",           entity_BeenDestroyed},
    {nullptr, nullptr},
};

} // namespace osc::lua
