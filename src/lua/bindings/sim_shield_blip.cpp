/// Shields and blips, both entities.
#include "lua/bindings/moho_internal.hpp"

#include "sim/decoy.hpp"
#include "sim/unit.hpp"
#include "sim/sim_state.hpp"
#include "sim/entity_registry.hpp"
#include "blueprints/blueprint_store.hpp"

namespace osc::lua {

// Empty, as in retail: a shield is an entity, and the rest is shield.lua. The table is there for
// Class(moho.shield_methods, Entity), where a method that Entity has too would be ambiguous.
const MethodEntry shield_methods[] = {
    {nullptr, nullptr},
};

// Blips. Each question is one bit of what the named army knows about the blip's unit (exe
// 0x005c94a0 ff.). It is about the unit, never about the place.

/// The unit of a blip that is not over, else 0: another blip may have come after it.
static u32 blip_entity_id(lua_State* L) {
    if (!lua_istable(L, 1)) return 0;
    lua_pushstring(L, "_c_blip");
    lua_rawget(L, 1);
    const bool over = !lua_toboolean(L, -1);
    lua_pop(L, 1);
    return over ? 0 : handle_entity_id(L, 1);
}

/// What an army knows, or whichever army has the blip, for the questions that name none.
static const sim::BlipSnapshot* blip_record(lua_State* L, i32 army) {
    const auto* sim = get_sim(L);
    return sim && army >= 0 ? sim->get_blip_snapshot(blip_entity_id(L), static_cast<u32>(army)) : nullptr;
}
static const sim::BlipSnapshot* blip_record(lua_State* L) {
    const auto* sim = get_sim(L);
    return sim ? sim->any_blip_snapshot(blip_entity_id(L)) : nullptr;
}

/// A blip follows its unit, known or not, until the unit is gone (Sim's beat
/// calls ReconBlip::Refresh for every blip, exe 0x007514ed).
static int blip_GetPosition(lua_State* L) {
    auto* e = check_entity(L);
    if (e) {
        push_vector3(L, e->position());
        return 1;
    }
    const auto* blip = blip_record(L);
    push_vector3(L, blip ? blip->last_known_position : sim::Vector3{});
    return 1;
}

static int push_recon_bit(lua_State* L, u8 flag) {
    const i32 army = lua_isnumber(L, 2)
                         ? static_cast<i32>(lua_tonumber(L, 2)) - 1
                         : -1;
    const auto* blip = blip_record(L, army);
    lua_pushboolean(L, blip && (blip->flags & flag) ? 1 : 0);
    return 1;
}

static int blip_IsSeenNow(lua_State* L) {
    return push_recon_bit(L, sim::kReconLosNow);
}
static int blip_IsSeenEver(lua_State* L) {
    return push_recon_bit(L, sim::kReconLosEver);
}
static int blip_IsOnRadar(lua_State* L) {
    return push_recon_bit(L, sim::kReconRadar);
}
static int blip_IsOnSonar(lua_State* L) {
    return push_recon_bit(L, sim::kReconSonar);
}
static int blip_IsOnOmni(lua_State* L) {
    return push_recon_bit(L, sim::kReconOmni);
}
static int blip_IsMaybeDead(lua_State* L) {
    return push_recon_bit(L, sim::kReconMaybeDead);
}
static int blip_IsKnownFake(lua_State* L) {
    return push_recon_bit(L, sim::kReconKnownFake);
}

/// Of a decoy it is the unit that made it.
static int blip_GetSource(lua_State* L) {
    const sim::Entity* e = check_entity(L);
    if (e && e->is_decoy()) e = static_cast<const sim::Decoy*>(e)->unit();
    if (!e || e->lua_table_ref() < 0) {
        lua_pushnil(L);
        return 1;
    }
    lua_rawgeti(L, LUA_REGISTRYINDEX, e->lua_table_ref());
    return 1;
}

static int blip_GetBlueprint(lua_State* L) {
    auto* e = check_entity(L);
    std::string bp_id;
    if (e)
        bp_id = e->blueprint_id();
    if (bp_id.empty()) // gone, or a decoy
        if (const auto* blip = blip_record(L))
            bp_id = blip->source_blueprint;
    if (bp_id.empty()) { lua_pushnil(L); return 1; }
    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (lua_istable(L, -1)) {
        lua_pushstring(L, bp_id.c_str());
        lua_rawget(L, -2);
        lua_remove(L, -2); // remove __blueprints table
    } else {
        lua_pop(L, 1);
        lua_pushnil(L);
    }
    return 1;
}

/// Whose unit the blip is of: 0-based, -1 when nobody can tell any more.
static i32 blip_owner(lua_State* L) {
    auto* e = check_entity(L);
    if (e) return e->army();
    const auto* blip = blip_record(L);
    return blip ? blip->entity_army : -1;
}

static int blip_GetArmy(lua_State* L) {
    const i32 army = blip_owner(L);
    lua_pushnumber(L, army >= 0 ? army + 1 : -1);
    return 1;
}

static int blip_GetAIBrain(lua_State* L) {
    const i32 army = blip_owner(L);
    auto* sim = get_sim(L);
    auto* brain = sim && army >= 0 ? sim->get_army(army) : nullptr;
    if (!brain || brain->lua_table_ref() < 0) { lua_pushnil(L); return 1; }
    lua_rawgeti(L, LUA_REGISTRYINDEX, brain->lua_table_ref());
    return 1;
}

/// A blip outlives its unit while an army may still take it for alive.
static int blip_BeenDestroyed(lua_State* L) {
    const bool there = blip_entity_id(L) != 0 && (check_entity(L) || blip_record(L));
    lua_pushboolean(L, there ? 0 : 1);
    return 1;
}

/// The unit's own, by which the interface knows the blip as well: the camera is told to follow
/// it by this.
static int blip_GetEntityId(lua_State* L) {
    push_entity_id(L, handle_entity_id(L, 1));
    return 1;
}

const MethodEntry blip_methods[] = {
    {"GetSource",        blip_GetSource},
    {"IsOnRadar",        blip_IsOnRadar},
    {"IsOnSonar",        blip_IsOnSonar},
    {"IsOnOmni",         blip_IsOnOmni},
    {"IsSeenEver",       blip_IsSeenEver},
    {"IsSeenNow",        blip_IsSeenNow},
    {"GetBlueprint",     blip_GetBlueprint},
    {"GetPosition",      blip_GetPosition},
    {"GetArmy",          blip_GetArmy},
    {"GetAIBrain",       blip_GetAIBrain},
    {"BeenDestroyed",    blip_BeenDestroyed},
    {"GetEntityId",      blip_GetEntityId},
    {"IsKnownFake",      blip_IsKnownFake},
    {"IsMaybeDead",      blip_IsMaybeDead},
    {nullptr, nullptr},
};

} // namespace osc::lua
