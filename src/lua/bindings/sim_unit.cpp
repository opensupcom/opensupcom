/// Entities and units, and the small classes that belong to them: navigator, collision
/// detector, economy event, decal handle, entity category. The method tables repeat what a
/// class inherits, so other files name the entity functions here (moho_internal.hpp).
#include "core/game_profile.hpp"
#include "lua/quaternion_lua.hpp"
#include "lua/bindings/moho_internal.hpp"

#include "sim/combat_tally.hpp"
#include "sim/command_names.hpp"
#include "sim/unit.hpp"
#include "sim/entity.hpp"
#include "sim/entity_registry.hpp"
#include "sim/route.hpp"
#include "sim/sim_state.hpp"
#include "sim/navigator.hpp"
#include "sim/weapon.hpp"
#include "sim/aa_stats.hpp"
#include "sim/manipulator.hpp"
#include "sim/army_brain.hpp"
#include "sim/unit_command.hpp"
#include "sim/economy_event.hpp"
#include "sim/bone_data.hpp"
#include "sim/thread_manager.hpp"
#include "sim/projectile.hpp"
#include "sim/prop.hpp"
#include "sim/prop_ledger.hpp"
#include "map/pathfinder.hpp"
#include "map/pathfinding_grid.hpp"
#include "map/terrain.hpp"
#include "map/visibility_grid.hpp"
#include "blueprints/blueprint_store.hpp"
#include "core/maths.h"
#include "lua/category_utils.hpp"
#include "lua/factory_queue.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "lua/lua_state.hpp"
#include "ui/input_handler.hpp"

#include <cstring>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>

namespace osc::lua {

constexpr u64 unit_stack_count(int count) {
    return u64{1} << count;
}

constexpr u64 entity_stack_count(int count) {
    return u64{1} << count;
}

constexpr u64 entity_stack_range(int first, int last) {
    u64 mask = 0;
    for (int count = first; count <= last; ++count)
        mask |= entity_stack_count(count);
    return mask;
}

/// For the log: what CanPathTo answered. With a no the AI gives up without a word.
static CanPathCensus g_canpath;
CanPathCensus& canpath_census() { return g_canpath; }

// -- Sounds --

static int entity_PlaySound(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim || !sim->has_listener()) return 0;

    auto* e = check_entity(L);
    if (!e) return 0;

    std::string bank, cue, cutoff;
    if (!extract_sound_table(L, 2, bank, cue, &cutoff)) return 0;
    sim->play_sound(*e, bank, cue, cutoff);
    return 0;
}

/// entity:SetAmbientSound(sound, nil); nil for no sound. Heard from the end of the tick on, see
/// SimState::update_sounds().
static int entity_SetAmbientSound(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim || !sim->has_listener()) return 0;

    auto* e = check_entity(L);
    if (!e) return 0;

    auto sound = std::make_shared<SoundCue>();
    if (!extract_sound_table(L, 2, sound->bank, sound->cue, &sound->cutoff)) sound.reset();
    sim->set_ambient_sound(*e, std::move(sound));
    return 0;
}

int weapon_PlaySound(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim || !sim->has_listener()) return 0;

    auto* unit = check_owner_unit(L);
    if (!unit) return 0;

    std::string bank, cue, cutoff;
    if (!extract_sound_table(L, 2, bank, cue, &cutoff)) return 0;
    sim->play_sound(*unit, bank, cue, cutoff);
    return 0;
}

/// By name or number; 0, the root, if there is none.
i32 resolve_bone_index(const sim::Entity* e, lua_State* L, int arg) {
    auto* bd = e->bone_data();
    if (!bd) return 0; // fallback root

    if (lua_type(L, arg) == LUA_TSTRING) {
        std::string name = lua_tostring(L, arg);
        i32 idx = bd->find_bone(name);
        return (idx >= 0) ? idx : 0; // fallback to root
    }
    if (lua_type(L, arg) == LUA_TNUMBER) {
        i32 idx = static_cast<i32>(lua_tonumber(L, arg));
        return bd->is_valid(idx) ? idx : 0;
    }
    return 0; // default to root
}

/// See entity_bone_world_position.
static sim::Vector3 bone_world_position(const sim::Entity* e, i32 bone_idx) {
    return sim::entity_bone_world_position(*e, bone_idx);
}

static int entity_GetBoneCount(lua_State* L) {
    auto* e = check_entity(L);
    if (!e) { lua_pushnumber(L, 1); return 1; }
    auto* bd = e->bone_data();
    lua_pushnumber(L, bd ? bd->bone_count() : 1);
    return 1;
}

// entity:GetBoneName(index): from 0 to GetBoneCount() - 1, and nil outside of that. Scripts
// that count one too far rely on the nil.
static int entity_GetBoneName(lua_State* L) {
    auto* e = check_entity(L);
    if (!e) { lua_pushnil(L); return 1; }
    auto* bd = e->bone_data();
    if (!bd) { lua_pushnil(L); return 1; }
    if (lua_type(L, 2) != LUA_TNUMBER) { lua_pushnil(L); return 1; }
    const i32 idx = static_cast<i32>(lua_tonumber(L, 2));
    if (!bd->is_valid(idx)) { lua_pushnil(L); return 1; }
    lua_pushstring(L, bd->bones[static_cast<size_t>(idx)].name.c_str());
    return 1;
}

static int entity_IsValidBone(lua_State* L) {
    auto* e = check_entity(L);
    if (!e) { lua_pushboolean(L, 0); return 1; }
    auto* bd = e->bone_data();
    if (!bd) { lua_pushboolean(L, 0); return 1; }

    if (lua_type(L, 2) == LUA_TSTRING) {
        std::string name = lua_tostring(L, 2);
        lua_pushboolean(L, bd->find_bone(name) >= 0 ? 1 : 0);
    } else if (lua_type(L, 2) == LUA_TNUMBER) {
        i32 idx = static_cast<i32>(lua_tonumber(L, 2));
        lua_pushboolean(L, bd->is_valid(idx) ? 1 : 0);
    } else {
        lua_pushboolean(L, 0);
    }
    return 1;
}

/// Three numbers and no vector: the scripts take x, y and z.
static int entity_GetBoneDirection(lua_State* L) {
    auto push_dir = [L](const Vector3& v) {
        lua_pushnumber(L, v.x);
        lua_pushnumber(L, v.y);
        lua_pushnumber(L, v.z);
        return 3;
    };
    auto* e = check_entity(L);
    if (!e) return push_dir({0, 0, 1});
    auto* bd = e->bone_data();
    if (!bd || lua_gettop(L) < 2) {
        // Without a bone, the way the entity looks.
        return push_dir(sim::quat_rotate(e->orientation(), {0, 0, 1}));
    }
    i32 idx = resolve_bone_index(e, L, 2);
    return push_dir(sim::entity_bone_world_axis(*e, idx, 2));
}

int entity_GetPosition(lua_State* L) {
    auto* e = check_entity(L);
    if (!e) {
        push_vector3(L, {0, 0, 0});
        return 1;
    }
    auto* sim = get_sim(L);
    // The table is kept in the simulation's Lua state only. Coroutines share its registry, so
    // that is what is compared.
    const bool in_sim_vm = sim && sim->lua_state() &&
        lua_topointer(L, LUA_REGISTRYINDEX) ==
            lua_topointer(sim->lua_state(), LUA_REGISTRYINDEX);
    if (lua_gettop(L) == 1 && in_sim_vm) {
        // One table for each entity, which is brought up to date and returned on every call
        // (exe 0x00696720). Asking for a bone gives a new one.
        if (e->lua_position_ref() < 0) {
            push_vector3(L, e->position());
            lua_pushvalue(L, -1);
            e->set_lua_position_ref(luaL_ref(L, LUA_REGISTRYINDEX));
        } else {
            lua_rawgeti(L, LUA_REGISTRYINDEX, e->lua_position_ref());
            const auto p = e->position();
            // With lua_settable, as retail does it.
            lua_pushnumber(L, 1); lua_pushnumber(L, p.x); lua_settable(L, -3);
            lua_pushnumber(L, 2); lua_pushnumber(L, p.y); lua_settable(L, -3);
            lua_pushnumber(L, 3); lua_pushnumber(L, p.z); lua_settable(L, -3);
        }
        return 1;
    }
    if (lua_gettop(L) >= 2 && e->bone_data() &&
        (lua_type(L, 2) == LUA_TSTRING || lua_type(L, 2) == LUA_TNUMBER)) {
        i32 idx = resolve_bone_index(e, L, 2);
        push_vector3(L, bone_world_position(e, idx));
        return 1;
    }
    push_vector3(L, e->position());
    return 1;
}

static int entity_GetPositionXYZ(lua_State* L) {
    auto* e = check_entity(L);
    if (!e) {
        lua_pushnumber(L, 0);
        lua_pushnumber(L, 0);
        lua_pushnumber(L, 0);
        return 3;
    }
    sim::Vector3 position = e->position();
    if (lua_gettop(L) >= 2 && e->bone_data() &&
        (lua_type(L, 2) == LUA_TSTRING || lua_type(L, 2) == LUA_TNUMBER)) {
        position = bone_world_position(e, resolve_bone_index(e, L, 2));
    }
    lua_pushnumber(L, position.x);
    lua_pushnumber(L, position.y);
    lua_pushnumber(L, position.z);
    return 3;
}

// Entity:GetCollisionExtents() -> {Min, Max} in the world (exe 0x00693510).
static int entity_GetCollisionExtents(lua_State* L) {
    auto* e = check_entity(L);
    if (!e) {
        lua_pushnil(L);
        return 1;
    }

    const sim::CollideBox box = sim::entity_collide_box(*e);
    const sim::Vector3 minimum{box.centre.x - box.half.x,
                               box.centre.y - box.half.y,
                               box.centre.z - box.half.z};
    const sim::Vector3 maximum{box.centre.x + box.half.x,
                               box.centre.y + box.half.y,
                               box.centre.z + box.half.z};

    lua_newtable(L);
    lua_pushstring(L, "Min");
    push_vector3(L, minimum);
    lua_rawset(L, -3);
    lua_pushstring(L, "Max");
    push_vector3(L, maximum);
    lua_rawset(L, -3);
    return 1;
}

int entity_GetHeading(lua_State* L) {
    auto* e = check_entity(L);
    if (!e) { lua_pushnumber(L, 0); return 1; }
    const auto& q = e->orientation();
    // Where it looks, on a slope as well (exe 0x0056c500).
    f32 heading = maths::atan2(
        2.0f * (q.w * q.y + q.x * q.z),
        1.0f - 2.0f * (q.x * q.x + q.y * q.y));
    lua_pushnumber(L, heading);
    return 1;
}

/// Unit:CalculateWorldPositionFromRelative({x,y,z}) -> {x,y,z}, with the whole rotation of the
/// unit (exe 0x006cdf70).
static int unit_CalculateWorldPositionFromRelative(lua_State* L) {
    auto* unit = check_unit(L);
    if (!unit || !lua_istable(L, 2)) {
        push_vector3(L, unit ? unit->position() : sim::Vector3{});
        return 1;
    }

    sim::Vector3 relative{};
    lua_rawgeti(L, 2, 1);
    relative.x = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    lua_rawgeti(L, 2, 2);
    relative.y = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    lua_rawgeti(L, 2, 3);
    relative.z = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 1);

    const sim::Vector3 rotated = sim::quat_rotate(unit->orientation(), relative);
    const auto& origin = unit->position();
    push_vector3(L, {origin.x + rotated.x,
                     origin.y + rotated.y,
                     origin.z + rotated.z});
    return 1;
}

int entity_SetPosition(lua_State* L) {
    auto* e = check_entity(L);
    if (!e) return 0;

    if (lua_istable(L, 2)) {
        lua_rawgeti(L, 2, 1);
        lua_rawgeti(L, 2, 2);
        lua_rawgeti(L, 2, 3);
        sim::Vector3 v;
        v.x = static_cast<f32>(lua_tonumber(L, -3));
        v.y = static_cast<f32>(lua_tonumber(L, -2));
        v.z = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 3);
        e->set_position(v);
        // The third argument means at once: there is no movement from the old place, for the
        // picture nor for what aims at it (exe 0x0069667b).
        if (lua_toboolean(L, 3)) {
            e->snap_sim_position();
            e->snap_presentation_transform();
        }
    }
    return 0;
}

int entity_GetOrientation(lua_State* L) {
    auto* e = check_entity(L);
    sim::Quaternion q;
    if (e) q = e->orientation();
    osc::lua::push_quaternion(L, q.x, q.y, q.z, q.w);
    return 1;
}

int entity_SetOrientation(lua_State* L) {
    auto* e = check_entity(L);
    if (!e) return 0;

    if (lua_istable(L, 2)) {
        sim::Quaternion q;
        lua_rawgeti(L, 2, 1);
        q.x = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        lua_rawgeti(L, 2, 2);
        q.y = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        lua_rawgeti(L, 2, 3);
        q.z = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        lua_rawgeti(L, 2, 4);
        q.w = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        e->set_orientation(q);
        // The same for the rotation.
        if (lua_toboolean(L, 3)) {
            e->snap_sim_position();
            e->snap_presentation_transform();
        }
    }
    return 0;
}

int entity_GetHealth(lua_State* L) {
    auto* e = check_entity(L);
    lua_pushnumber(L, e ? e->health() : 0);
    return 1;
}

/// OSC_COMBAT_TALLY. The one place where a script takes health; the instigator is argument 2.
static void tally_loss(lua_State* L, const sim::Entity& e, f32 before) {
    auto* sim = sim::CombatTally::on() && e.health() < before ? get_sim(L) : nullptr;
    if (sim) sim::CombatTally::instance().lost(*sim, check_entity(L, 2), e, before - e.health());
}

int entity_SetHealth(lua_State* L) {
    auto* e = check_entity(L);
    if (!e) return 0;
    f32 h = static_cast<f32>(lua_tonumber(L, 3));
    const f32 before = e->health();
    e->adjust_health(h - before, L);
    tally_loss(L, *e, before);
    if (sim::AaStats::instance().enabled())
        sim::AaStats::instance().record_health_loss(before, e->health());
    return 0;
}

int entity_GetMaxHealth(lua_State* L) {
    auto* e = check_entity(L);
    lua_pushnumber(L, e ? e->max_health() : 0);
    return 1;
}

int entity_SetMaxHealth(lua_State* L) {
    auto* e = check_entity(L);
    if (!e) return 0;
    f32 h = static_cast<f32>(lua_tonumber(L, 2));
    e->set_max_health(h);
    return 0;
}

int entity_AdjustHealth(lua_State* L) {
    auto* e = check_entity(L);
    if (!e) return 0;
    f32 delta = static_cast<f32>(lua_tonumber(L, 3));
    const f32 before = e->health();
    e->adjust_health(delta, L);
    tally_loss(L, *e, before);
    if (sim::AaStats::instance().enabled())
        sim::AaStats::instance().record_health_loss(before, e->health());
    return 0;
}

/// The two errors of retail's game-object extractor; see check_entity_or_raise.
void raise_no_game_object(lua_State* L, int idx) {
    bool has_slot = false;
    if (lua_istable(L, idx)) {
        lua_pushstring(L, "_c_object");
        lua_rawget(L, idx);
        has_slot = !lua_isnil(L, -1);
        lua_pop(L, 1);
    }
    if (has_slot) luaL_error(L, "this object no longer exists");
    luaL_error(L, "no object of the game here (a method needs a colon: object:Method())");
}

int entity_GetEntityId(lua_State* L) {
    // Raises for a table whose object is gone, as retail does (0x005aeaf0 for
    // an Entity, 0x00828720 for a UserUnit). One that is dying still answers:
    // retail empties the handle when it frees the object, not before.
    auto* e = check_entity(L);
    if (!e) raise_no_game_object(L, 1);
    push_entity_id(L, e->entity_id());
    return 1;
}

int entity_GetArmy(lua_State* L) {
    auto* e = check_entity(L);
    // 1-based, as ArmyBrains and ListArmies.
    lua_pushnumber(L, (e && e->army() >= 0) ? e->army() + 1 : -1);
    return 1;
}

int entity_GetBlueprint(lua_State* L) {
    auto* e = check_entity(L);
    if (!e || e->blueprint_id().empty()) {
        lua_pushnil(L);
        return 1;
    }

    // Through this state's own __blueprints: the references of the store belong to the
    // simulation's state and mean nothing in the interface's. Its keys are in lower case.
    std::string bp_key = e->blueprint_id();
    std::transform(bp_key.begin(), bp_key.end(), bp_key.begin(),
                   [](unsigned char c) { return std::tolower(c); });

    const char* miss = nullptr;
    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (lua_istable(L, -1)) {
        lua_pushstring(L, bp_key.c_str());
        lua_rawget(L, -2);
        if (lua_istable(L, -1)) {
            lua_remove(L, -2); // drop __blueprints, leave the blueprint table
            return 1;
        }
        miss = lua_isnil(L, -1) ? "__blueprints has no such id"
                                : "__blueprints entry is not a table";
        lua_pop(L, 1);
    } else {
        miss = "no __blueprints global in this Lua state";
    }
    lua_pop(L, 1);

    // The store, which is right in its own state only, so the log says who came here.
    blueprints::note_blueprint_lookup_fallback(e->blueprint_id().c_str(), miss);

    auto* store = LuaState::get_blueprint_store(L);
    if (!store) {
        lua_pushnil(L);
        return 1;
    }
    auto* entry = store->find(e->blueprint_id());
    if (!entry) {
        lua_pushnil(L);
        return 1;
    }
    store->push_lua_table(*entry, L);
    return 1;
}

int entity_GetFractionComplete(lua_State* L) {
    auto* e = check_entity(L);
    lua_pushnumber(L, e ? e->fraction_complete() : 1.0);
    return 1;
}

// Entity:Kill(instigator, type, excessDamageRatio). Starts the death and does not remove: it
// calls the script's OnKilled, and the script decides about the wreck, the animation and when
// to call Destroy.
static int entity_Kill(lua_State* L) {
    auto* e = check_entity(L);
    if (!e || e->gone()) return 0; // what is on its way out is dead (Moho 0x102880cb)

    // Counted before anything is pushed: a call without an instigator must not hand something
    // else to the script.
    const int caller_args = lua_gettop(L);
    f64 overkill = caller_args >= 4 && lua_isnumber(L, 4) ? lua_tonumber(L, 4) : 0.0;

    // A unit's script is asked first, and one that says no is left alone, but for a
    // commander who is off the ground that is played on (Unit::Kill, exe 0x006aeb6a
    // to 0x006aec26).
    if (e->is_unit() && !e->is_killed()) {
        auto* unit = static_cast<sim::Unit*>(e);
        auto* sim = get_sim(L);
        if (!unit->script_says(L, "CheckCanBeKilled") &&
            !(unit->has_category("COMMAND") && sim && !sim->on_playable_ground(unit->position())))
            return 0;
        if (e->is_killed()) return 0; // by its own answer
        unit->set_unit_state("NoCost", true); // the unit cap forgets it now (0x006aec32)
        // Whoever carries it lets it go while it still lives, and it falls (0x006aed1b,
        // TransportDetachUnit). Over ground on which it cannot stand it stays, and the
        // carrier hears OnAttachedKilled below. What is stored falls nowhere. Neither
        // leaves a wreck (0x006aed4a).
        if (sim && unit->is_loaded()) {
            auto* on = sim->entity_registry().find(unit->transport_id());
            if (on && on->is_unit() && !unit->storage_engaged())
                static_cast<sim::Unit*>(on)->let_go(unit->entity_id(), *sim, L);
            overkill = 10.0;
        }
        // Less than half of one leaves no wreck (0x006aed4f).
        if (unit->is_being_built() && unit->fraction_complete() < 0.5f) overkill = 10.0;
        unit->call_lua_method(L, "SetDead"); // (0x006aed7d)
    }

    // Only once: damage goes on landing on a unit that is dying. The flag is on the entity,
    // because the script sets self.Dead only in the handler that is called here.
    if (!e->mark_killed()) return 0;

    // The army of whoever is named as the instigator gets the kill, whoever did the damage
    // before; without one, nobody. Something that is dead already is asked first (exe
    // 0x006aeb4c).
    u32 instigator_id = 0;
    i32 killer_army = -1;
    if (e->is_unit() && caller_args >= 2 && lua_istable(L, 2)) {
        if (auto* inst = check_entity(L, 2)) {
            instigator_id = inst->entity_id();
            killer_army = inst->army();
        }
    }

    // For the log: who killed a prop, with the blueprint. Destroy is always called from the
    // same line.
    if (e->is_prop()) {
        auto& led = sim::prop_ledger();
        led.killed++;
        std::string site = "<no lua frame — C++ killed it>";
        lua_Debug ar;
        if (lua_getstack(L, 1, &ar) && lua_getinfo(L, "Sl", &ar) &&
            ar.currentline > 0)
            site = std::string(ar.short_src) + ":" +
                   std::to_string(ar.currentline);
        // A handle from an earlier match comes back as null.
        if (caller_args >= 2) {
            auto* inst = check_entity(L, 2);
            site += inst ? " [by " + inst->blueprint_id() + "]" : " [by nil]";
        } else {
            site += " [no instigator]";
        }
        auto& s = led.killed_by_site[site];
        s.count++;
        if (s.blueprints.size() < 32) s.blueprints[e->blueprint_id()]++;
        if (s.sample_positions.size() < 8) {
            const auto& p = e->position();
            s.sample_positions.push_back({p.x, p.y, p.z});
        }
    }

    // It stays for the length of its death, and nobody is to shoot at it.
    e->set_do_not_target(true);

    // Before OnKilled. How it ended is counted in entity_FinalizeDestroy.
    if (e->is_unit() && static_cast<sim::Unit*>(e)->is_air_unit()) ++sim::death_census().air_deaths;

    // Who carries it hears of it first, and a dying transport takes its cargo with it
    // before its own script knows (Entity::Kill, DLL 0x1025e3b0; Unit::Kill,
    // 0x10287b17).
    if (e->is_unit()) {
        auto* unit = static_cast<sim::Unit*>(e);
        if (auto* sim = get_sim(L)) {
            auto* carrier = unit->is_loaded() ? sim->entity_registry().find(unit->transport_id()) : nullptr;
            if (carrier && carrier->is_unit())
                static_cast<sim::Unit*>(carrier)->call_lua_method_with_entity(L, "OnAttachedKilled", unit);
            if (unit->is_air_transport())
                spdlog::debug("Transport: #{} of army {} is lost, {} aboard", unit->entity_id(), unit->army(),
                             unit->cargo_ids().size());
            unit->let_all_go(true, *sim, L);
        }
    }

    // The dead have no orders, and what it was doing ends here (0x10287b2c,
    // before OnKilled): what it was capturing goes free, a reclaim stops
    // earning. A build says nothing, for the worker is dead.
    if (e->is_unit())
        if (auto* sim = get_sim(L))
            static_cast<sim::Unit*>(e)->end_task(L, sim->entity_registry(),
                                                 sim->pathfinding_grid());

    // The instigator's own KILLS, which vanilla's veterans go by, after OnKilled has returned
    // (exe 0x00698af3), because the script adds one itself before. Not for a victim that is
    // BENIGN, and not within one army; an ally's kill counts.
    auto credit_kills_stat = [&]() {
        if (!e->is_unit() || instigator_id == 0) return;
        // By its id, since OnKilled may have destroyed it.
        auto* sim = get_sim(L);
        auto* inst = sim ? sim->entity_registry().find(instigator_id) : nullptr;
        if (!inst || !inst->is_unit()) return;
        auto* victim_u = static_cast<sim::Unit*>(e);
        auto* inst_u = static_cast<sim::Unit*>(inst);
        if (inst_u->army() == victim_u->army()) return;
        if (victim_u->has_category("BENIGN")) return;
        inst_u->set_stat("KILLS", inst_u->get_stat("KILLS", 0.0) + 1.0);
    };

    // The armies' accounts come right after that, whatever the script made of it (exe
    // 0x006aeeca). The names are the original's: what an army has lost is "Units_Killed", what
    // it has killed "Enemies_Killed".
    auto count_death = [&]() {
        auto* sim = get_sim(L);
        auto* owner = sim && e->is_unit() ? sim->get_army(e->army()) : nullptr;
        if (!owner) return;
        const auto& victim = static_cast<const sim::Unit&>(*e);
        if (sim::CombatTally::on()) sim::CombatTally::instance().killed(*sim, check_entity(L, 2), victim);
        owner->on_unit_killed(victim);
        auto* killer = killer_army >= 0 && owner->is_enemy(killer_army)
                           ? sim->get_army(killer_army) : nullptr;
        if (killer) killer->on_enemy_killed(victim);
    };

    // OnKilled(self, instigator, type, overkillRatio).
    lua_pushstring(L, "OnKilled");
    lua_gettable(L, 1);
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 1);
        credit_kills_stat();
        count_death();
        return entity_Destroy(L);
    }

    lua_pushvalue(L, 1);                                   // self
    if (caller_args >= 2) lua_pushvalue(L, 2); else lua_pushnil(L);
    if (caller_args >= 3 && lua_isstring(L, 3)) lua_pushvalue(L, 3);
    else lua_pushstring(L, "Normal");
    lua_pushnumber(L, overkill);

    const int killed_rc = lua_pcall(L, 4, 0, 0);
    credit_kills_stat();
    count_death();
    if (killed_rc == 0) {
        ++sim::death_census().on_killed;
    } else {
        spdlog::warn("OnKilled error: {}", lua_tostring(L, -1));
        lua_pop(L, 1);
        // After an error in OnKilled nothing else would ever remove it.
        return entity_Destroy(L);
    }
    return 0;
}

/// The end of a destroyed entity, when the tick is over (Moho 0x10287f80, 0x1025e4b0). Once:
/// another Destroy from in here is one too many, and entity_Destroy says so.
/// `transferred`: the unit lives on as another army's, so nobody hears of a death.
static int entity_FinalizeDestroy(lua_State* L) {
    auto* e = check_entity(L);
    if (e && !e->gone()) {
        e->mark_gone();
        const bool transferred = e->changed_hands();

        // Destroy does not ask whether the unit can be killed; only Kill does (exe 0x00680580,
        // 0x006aeb6a). The scripts end their build bots this way.

        if (auto* sim = get_sim(L)) sim->set_ambient_sound(*e, nullptr);

        // A transport that was not killed lets its cargo go, and its scripts hear of
        // each; what a carrier has stored is destroyed with it (Unit::OnDestroy, DLL
        // 0x10287f80). Killed, it has done so already (entity_Kill). A unit that
        // changes hands has nobody aboard any more.
        if (e->is_unit()) {
            auto* unit = static_cast<sim::Unit*>(e);
            auto* sim = get_sim(L);
            if (sim && !unit->cargo_ids().empty()) {
                unit->let_all_go(false, *sim, L);
                unit->drop_the_rest(sim->entity_registry(), L);
            }
        }

        // Whoever has heard OnStartBuild for this unit hears OnStopBuild now, before the
        // threads of the next tick run: those would use a unit that is gone. The table still
        // answers. That the build has failed, the builder learns when it looks next.
        if (e->is_unit() && !transferred) {
            if (auto* sim = get_sim(L)) {
                auto& reg = sim->entity_registry();
                // By their ids, because the scripts may make and destroy units.
                const u32 dying_id = e->entity_id();
                const auto engaged = [&](u32 id) -> sim::Unit* {
                    auto* other = reg.find(id);
                    if (!other || other->destroyed() || !other->is_unit()) return nullptr;
                    auto* unit = static_cast<sim::Unit*>(other);
                    return unit->task().engaged && unit->task().target == dying_id ? unit
                                                                                   : nullptr;
                };
                std::vector<u32> ids;
                for (u32 id : reg.ordered_unit_ids())
                    if (engaged(id)) ids.push_back(id);
                for (u32 id : ids)
                    if (auto* unit = engaged(id)) unit->disengage(L, reg);
            }
        }

        if (e->is_unit()) {
            auto* unit = static_cast<sim::Unit*>(e);
            if (!unit->adjacent_unit_ids().empty()) {
                auto* sim = get_sim(L);
                std::vector<u32> adj_snap(unit->adjacent_unit_ids().begin(),
                                          unit->adjacent_unit_ids().end());
                std::sort(adj_snap.begin(), adj_snap.end()); // as every set of units is (0x005899a8)
                for (u32 adj_id : adj_snap) {
                    auto* adj_e = sim ? sim->entity_registry().find(adj_id) : nullptr;
                    if (!adj_e || !adj_e->is_unit()) continue;
                    auto* adj_u = static_cast<sim::Unit*>(adj_e);
                    adj_u->remove_adjacent(e->entity_id());

                    if (e->lua_table_ref() >= 0 && adj_e->lua_table_ref() >= 0) {
                        lua_rawgeti(L, LUA_REGISTRYINDEX, e->lua_table_ref());
                        int self_tbl = lua_gettop(L);
                        lua_pushstring(L, "OnNotAdjacentTo");
                        lua_gettable(L, self_tbl);
                        if (lua_isfunction(L, -1)) {
                            lua_pushvalue(L, self_tbl);
                            lua_rawgeti(L, LUA_REGISTRYINDEX, adj_e->lua_table_ref());
                            if (lua_pcall(L, 2, 0, 0) != 0) {
                                spdlog::warn("OnNotAdjacentTo(self) error: {}",
                                             lua_tostring(L, -1));
                                lua_pop(L, 1);
                            }
                        } else {
                            lua_pop(L, 1);
                        }
                        lua_pop(L, 1);
                    }

                    // Fire OnNotAdjacentTo(neighbor, self) on neighbor
                    if (adj_e->lua_table_ref() >= 0 && e->lua_table_ref() >= 0) {
                        lua_rawgeti(L, LUA_REGISTRYINDEX, adj_e->lua_table_ref());
                        int nb_tbl = lua_gettop(L);
                        lua_pushstring(L, "OnNotAdjacentTo");
                        lua_gettable(L, nb_tbl);
                        if (lua_isfunction(L, -1)) {
                            lua_pushvalue(L, nb_tbl);
                            lua_rawgeti(L, LUA_REGISTRYINDEX, e->lua_table_ref());
                            if (lua_pcall(L, 2, 0, 0) != 0) {
                                spdlog::warn("OnNotAdjacentTo(neighbor) error: {}",
                                             lua_tostring(L, -1));
                                lua_pop(L, 1);
                            }
                        } else {
                            lua_pop(L, 1);
                        }
                        lua_pop(L, 1);
                    }
                }
                unit->clear_adjacents();
            }
        }

        // Nothing is scored here: entity_Kill has counted the dead, and whoever goes
        // without having been killed (reclaimed, upgraded, taken away by a script) is
        // nobody's loss.
        if (e->is_unit() && !transferred) {
            auto* dying_unit = static_cast<sim::Unit*>(e);
            ++sim::death_census().units_destroyed;
            if (!e->is_killed()) ++sim::death_census().destroyed_unkilled;
            if (e->is_killed() && dying_unit->is_air_unit()) {
                const bool impacted =
                    dying_unit->ground_impact_dispatched();
                if (impacted)
                    ++sim::death_census().air_deaths_impact;
                else
                    ++sim::death_census().air_deaths_nofall;

                // As the scripts see it. A field that is missing is no 0: without it a crash
                // always goes down to the ground.
                std::string field_desc;
                if (auto* bp_store = LuaState::get_blueprint_store(L)) {
                    const auto* bp_entry =
                        bp_store->find(dying_unit->blueprint_id());
                    if (!bp_entry) {
                        field_desc = "NO-BLUEPRINT";
                    } else if (auto seen = bp_store->get_number_field(
                                   *bp_entry, "DestroyNoFallRandomChance",
                                   L)) {
                        char buf[32];
                        std::snprintf(buf, sizeof buf, "%.6g", *seen);
                        field_desc = buf;
                    } else {
                        field_desc = "ABSENT";
                    }
                } else {
                    field_desc = "STORE-UNAVAILABLE";
                }
                spdlog::debug("[NOFALL] air death: bp={} "
                              "DestroyNoFallRandomChance={} branch={} built={}",
                              dying_unit->blueprint_id(), field_desc,
                              impacted ? "fall" : "nofall",
                              dying_unit->is_being_built() ? "being-built"
                                                           : "yes");
            }
            dying_unit->clear_damage_contributions();
        }

        u32 id = e->entity_id();

        // No explosion and no animation here: retail's Destroy only marks the entity and puts
        // it in a queue (exe 0x00680580). What a player sees of a death comes from the scripts,
        // before they call this.

        // Its work ends with it. What it was capturing goes free.
        if (e->is_unit())
            if (auto* sim = get_sim(L))
                static_cast<sim::Unit*>(e)->end_task(L, sim->entity_registry(),
                                                     sim->pathfinding_grid());

        // OnDestroy(self), while the entity can still answer. An error in it does not stop what
        // follows.
        {
            lua_pushstring(L, "OnDestroy");
            lua_gettable(L, 1); // through the metatable — OnDestroy is on the class
            if (lua_isfunction(L, -1)) {
                lua_pushvalue(L, 1); // self
                if (lua_pcall(L, 1, 0, 0) != 0) {
                    spdlog::warn("OnDestroy error: {}", lua_tostring(L, -1));
                    lua_pop(L, 1);
                }
                static u64 s_on_destroy_dispatches = 0;
                spdlog::debug("OnDestroy dispatched (count={})",
                              ++s_on_destroy_dispatches);
            } else {
                lua_pop(L, 1); // nil / non-function
            }
        }

        // Scripts may keep these handles, so their pointers are cleared.
        if (e->is_unit()) {
            auto* unit = static_cast<sim::Unit*>(e);
            for (const auto& m : unit->manipulators()) {
                int ref = m->lua_wrapper_ref();
                if (ref >= 0) {
                    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
                    if (lua_istable(L, -1)) {
                        lua_pushstring(L, "_c_object");
                        lua_pushlightuserdata(L, nullptr);
                        lua_rawset(L, -3);
                    }
                    lua_pop(L, 1);
                    luaL_unref(L, LUA_REGISTRYINDEX, ref);
                    m->set_lua_wrapper_ref(-2); // LUA_NOREF
                }
            }
        }

        // Every weapon hears OnDestroy as well: that ends its state machine, whose thread would
        // otherwise wake up without a weapon. After the unit's own OnDestroy, which still uses
        // the weapons, and before their handles are cleared.
        if (e->is_unit()) {
            auto* unit = static_cast<sim::Unit*>(e);
            for (i32 i = 0; i < unit->weapon_count(); ++i) {
                auto* w = unit->get_weapon(i);
                if (!w || w->lua_table_ref < 0) continue;
                lua_rawgeti(L, LUA_REGISTRYINDEX, w->lua_table_ref);
                if (lua_istable(L, -1)) {
                    lua_pushstring(L, "OnDestroy");
                    lua_gettable(L, -2); // via metatable — it lives on the class
                    if (lua_isfunction(L, -1)) {
                        lua_pushvalue(L, -2); // self
                        if (lua_pcall(L, 1, 0, 0) != 0) {
                            spdlog::warn("weapon OnDestroy error: {}",
                                         lua_tostring(L, -1));
                            lua_pop(L, 1);
                        }
                    } else {
                        lua_pop(L, 1);
                    }
                }
                lua_pop(L, 1); // weapon table
            }
        }

        // Unregistering severs too; done here as well for a table whose sim is
        // already gone.
        sim::sever_lua_handles(L, *e);
        lua_pushstring(L, "_c_object");
        lua_pushlightuserdata(L, nullptr);
        lua_rawset(L, 1);

        auto* sim = get_sim(L);
        if (sim) sim->entity_registry().unregister_entity(id);
    }
    return 0;
}

static void note_prop_destroyed(lua_State* L, const sim::Entity& e, u32 tick) {
    auto& led = sim::prop_ledger();
    led.destroyed++;

    // Frame 0 is this function, frame 1 the script that called it.
    std::string site = "<no lua frame>";
    lua_Debug ar;
    if (lua_getstack(L, 1, &ar) && lua_getinfo(L, "Sl", &ar) && ar.currentline > 0)
        site = std::string(ar.short_src) + ":" + std::to_string(ar.currentline);

    auto& s = led.destroyed_by_site[site];
    s.count++;
    if (s.blueprints.size() < 32) s.blueprints[e.blueprint_id()]++;
    if (s.sample_positions.size() < 8) {
        const auto& p = e.position();
        s.sample_positions.push_back({p.x, p.y, p.z});
    }
    led.destroyed_by_tick_bucket[(tick / 300) * 300]++;
}

/// Entity:Destroy(). Puts it in a queue and does nothing else (exe 0x00680580): a unit whose
/// thread ends it is still in its platoon when the platoon's thread wakes up in the same tick,
/// and a missile makes its debris after its base class has destroyed it.
int entity_Destroy(lua_State* L) {
    auto* e = check_entity(L);
    auto* sim = get_sim(L);
    if (!e || !sim || e->destroy_begun()) return 0;
    if (e->is_prop()) note_prop_destroyed(L, *e, sim->tick_count());
    sim->queue_destroy(*e);
    return 0;
}

void finalize_destruction(lua_State* L, sim::SimState& owner, sim::Entity& e) {
    lua_pushcfunction(L, entity_FinalizeDestroy);
    if (e.lua_table_ref() >= 0) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, e.lua_table_ref());
    } else {
        lua_newtable(L);
        lua_pushstring(L, "_c_object");
        lua_pushlightuserdata(L, &e);
        lua_rawset(L, -3);
        lua_pushstring(L, "_entity_id");
        lua_pushnumber(L, e.entity_id());
        lua_rawset(L, -3);
    }
    if (lua_pcall(L, 1, 0, 0) != 0) {
        spdlog::warn("teardown error: {}", lua_tostring(L, -1));
        lua_pop(L, 1);
    }
    if (owner.entity_registry().find(e.entity_id()) == &e) {
        const int ref = e.lua_table_ref();
        if (ref >= 0) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
            if (lua_istable(L, -1)) {
                lua_pushstring(L, "_c_object");
                lua_pushlightuserdata(L, nullptr);
                lua_rawset(L, -3);
            }
            lua_pop(L, 1);
            luaL_unref(L, LUA_REGISTRYINDEX, ref);
            e.set_lua_table_ref(LUA_NOREF);
        }
        owner.entity_registry().unregister_entity(e.entity_id());
    }
}

void retire_entity_for_transfer(lua_State* L, sim::Entity& e) {
    auto* sim = get_sim(L);
    if (!sim || e.destroy_begun()) return;
    e.set_changed_hands();
    sim->queue_destroy(e); // the end of 0x0074dc40
}

int entity_BeenDestroyed(lua_State* L) {
    auto* e = check_entity(L);
    lua_pushboolean(L, !e || e->destroy_begun()); // exe 0x006986dc
    return 1;
}

static int entity_GetAIBrain(lua_State* L) {
    auto* e = check_entity(L);
    if (!e) { lua_pushnil(L); return 1; }

    auto* sim = get_sim(L);
    if (sim) {
        auto* brain = sim->get_army(e->army());
        if (brain && brain->lua_table_ref() >= 0) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, brain->lua_table_ref());
            return 1;
        }
    }

    // A table with the brain's methods, so that scripts of an army without a brain can go on.
    lua_newtable(L);
    lua_pushstring(L, "Army");
    lua_pushnumber(L, e->army() >= 0 ? e->army() + 1 : -1); // 1-based for FA Lua
    lua_rawset(L, -3);
    lua_getglobal(L, "moho");
    if (lua_istable(L, -1)) {
        lua_pushstring(L, "aibrain_methods");
        lua_rawget(L, -2);
        if (lua_istable(L, -1)) lua_setmetatable(L, -3);
        else lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return 1;
}

int unit_GetUnitId(lua_State* L) {
    auto* u = check_unit(L);
    lua_pushstring(L, u ? u->unit_id().c_str() : "");
    return 1;
}

int unit_GetBuildRate(lua_State* L) {
    auto* u = check_unit(L);
    lua_pushnumber(L, u ? u->build_rate() : 1);
    return 1;
}

static int unit_GetWeaponCount(lua_State* L) {
    auto* u = check_unit(L);
    lua_pushnumber(L, u ? u->weapon_count() : 0);
    return 1;
}

static int unit_GetCurrentLayer(lua_State* L) {
    auto* u = check_unit(L);
    lua_pushstring(L, u ? u->layer().c_str() : "Land");
    return 1;
}

static int unit_IsBeingBuilt(lua_State* L) {
    auto* u = check_unit(L);
    lua_pushboolean(L, u && u->is_being_built());
    return 1;
}

int unit_IsIdleState(lua_State* L) {
    auto* u = check_unit(L);
    bool idle = false;
    if (u) {
        idle = u->command_queue().empty() && !u->is_building() &&
               !u->is_being_built() && !u->is_repairing() &&
               !u->is_capturing();
    }
    lua_pushboolean(L, idle ? 1 : 0);
    return 1;
}

static int unit_IsUnitState(lua_State* L) {
    auto* u = check_unit(L);
    const char* state = luaL_checkstring(L, 2);
    bool result = false;
    if (u) {
        if (std::strcmp(state, "Building") == 0)
            result = u->in_building_state();
        else if (std::strcmp(state, "Moving") == 0)
            // FAF's fighter-bombers set up their attack run only while they are
            // not 'Moving'. On a patrol or an attack-move they are not.
            result = u->has_move_task();
        else if (std::strcmp(state, "Immobile") == 0)
            result = u->immobile();
        else if (std::strcmp(state, "BeingBuilt") == 0)
            result = u->is_being_built();
        else if (std::strcmp(state, "Guarding") == 0)
            result = !u->command_queue().empty() &&
                     u->command_queue().front().type == sim::CommandType::Guard;
        else if (std::strcmp(state, "Reclaiming") == 0)
            result = u->is_reclaiming();
        else if (std::strcmp(state, "Repairing") == 0)
            result = u->is_repairing();
        else if (std::strcmp(state, "Teleporting") == 0)
            result = u->is_teleporting();
        else if (std::strcmp(state, "Busy") == 0)
            result = u->busy();
        else if (std::strcmp(state, "BlockCommandQueue") == 0)
            result = u->block_command_queue();
        else if (std::strcmp(state, "Upgrading") == 0)
            // The scripts take an enhancement for an upgrade as well. A building has this state
            // for the whole of its upgrade, whatever order is in front (0x005fef54).
            result = u->has_unit_state("Upgrading") || u->is_enhancing();
        else if (std::strcmp(state, "Patrolling") == 0)
            // An attack-move is the same task (exe 0x006219eb).
            result = !u->command_queue().empty() &&
                     (u->command_queue().front().type == sim::CommandType::Patrol ||
                      u->command_queue().front().type == sim::CommandType::AggressiveMove);
        else if (std::strcmp(state, "Attacking") == 0)
            result = u->attacked().has_value();
        else if (std::strcmp(state, "Capturing") == 0)
            result = u->is_capturing();
        else if (std::strcmp(state, "BeingCaptured") == 0)
            result = u->is_being_captured();
        else if (std::strcmp(state, "Diving") == 0)
            result = u->layer() == "Sub" || u->layer() == "Seabed";
        else if (std::strcmp(state, "Enhancing") == 0)
            result = u->is_enhancing();
        else if (std::strcmp(state, "Paused") == 0)
            result = u->is_paused();
        else if (std::strcmp(state, "Attached") == 0)
            result = u->is_loaded();
        else if (std::strcmp(state, "TransportLoading") == 0)
            result = u->has_unit_state("TransportLoading");
        else if (std::strcmp(state, "TransportUnloading") == 0)
            result = u->has_unit_state("TransportUnloading");
        else
            result = u->has_unit_state(state);
    }
    lua_pushboolean(L, result ? 1 : 0);
    return 1;
}

static int unit_SetBusy(lua_State* L) {
    auto* u = check_unit(L);
    if (u) u->set_busy(lua_toboolean(L, 2) != 0);
    return 0;
}

static int unit_SetBlockCommandQueue(lua_State* L) {
    auto* u = check_unit(L);
    if (u) u->set_block_command_queue(lua_toboolean(L, 2) != 0);
    return 0;
}

static int unit_SetFireState(lua_State* L) {
    auto* u = check_unit(L);
    const char* text = lua_tostring(L, 2);
    const auto state = sim::Unit::parse_fire_state(text ? text : "");
    if (u && state) u->set_fire_state(*state);
    return 0;
}

static int unit_GetFireState(lua_State* L) {
    auto* u = check_unit(L);
    lua_pushnumber(L, u ? u->fire_state() : 0);
    return 1;
}

static int unit_GetNumBuildOrders(lua_State* L) {
    auto* u = check_unit(L);
    int count = 0;
    if (u) {
        // Only orders for blueprints of the category count (exe 0x006cdd30). An order for
        // several is several entries here, so each counts one.
        auto* store = LuaState::get_blueprint_store(L);
        for (const auto& cmd : u->command_queue()) {
            if (cmd.type != sim::CommandType::BuildMobile &&
                cmd.type != sim::CommandType::BuildFactory)
                continue;

            std::unordered_set<std::string> bp_cats;
            if (store) {
                if (const auto* entry = store->find(cmd.blueprint_id)) {
                    store->push_lua_table(*entry, L);
                    lua_pushstring(L, "CategoriesHash");
                    lua_rawget(L, -2);
                    if (lua_istable(L, -1)) {
                        lua_pushnil(L);
                        while (lua_next(L, -2) != 0) {
                            if (lua_type(L, -2) == LUA_TSTRING &&
                                lua_toboolean(L, -1)) {
                                bp_cats.insert(lua_tostring(L, -2));
                            }
                            lua_pop(L, 1);
                        }
                    }
                    lua_pop(L, 2); // CategoriesHash + blueprint
                }
            }

            if (osc::lua::categories_match(L, 2, bp_cats)) ++count;
        }
    }
    lua_pushnumber(L, count);
    return 1;
}

static int unit_GetGuards(lua_State* L) {
    auto* u = check_unit(L);
    auto* sim = get_sim(L);
    lua_newtable(L);
    if (!u || !sim) return 1;

    int result = lua_gettop(L);
    u32 my_id = u->entity_id();
    int idx = 1;

    // By ascending id, since scripts see the order.
    std::vector<const sim::Unit*> guards;
    sim->entity_registry().for_each_unit([&](const sim::Entity& e) {
        if (!e.is_unit()) return;
        const auto& other = static_cast<const sim::Unit&>(e);
        const auto& q = other.command_queue();
        if (q.empty()) return;
        const auto& front = q.front();
        if (front.type != sim::CommandType::Guard || front.target_id != my_id)
            return;
        if (other.lua_table_ref() < 0) return;
        guards.push_back(&other);
    });
    std::sort(guards.begin(), guards.end(),
              [](const sim::Unit* a, const sim::Unit* b) {
                  return a->entity_id() < b->entity_id();
              });
    for (const sim::Unit* other : guards) {
        lua_pushnumber(L, idx++);
        lua_rawgeti(L, LUA_REGISTRYINDEX, other->lua_table_ref());
        lua_rawset(L, result);
    }
    return 1;
}

static int unit_GetGuardedUnit(lua_State* L) {
    auto* u = check_unit(L);
    if (!u || u->command_queue().empty()) {
        lua_pushnil(L);
        return 1;
    }
    const auto& front = u->command_queue().front();
    if (front.type != sim::CommandType::Guard || front.target_id == 0) {
        lua_pushnil(L);
        return 1;
    }
    auto* sim = get_sim(L);
    if (!sim) { lua_pushnil(L); return 1; }
    auto* target = sim->entity_registry().find(front.target_id);
    if (!target || target->lua_table_ref() < 0) {
        lua_pushnil(L);
        return 1;
    }
    lua_rawgeti(L, LUA_REGISTRYINDEX, target->lua_table_ref());
    return 1;
}

// GetFocusUnit(): return the unit this unit is actively building/assisting/capturing
static int unit_GetFocusUnit(lua_State* L) {
    auto* u = check_unit(L);
    if (!u) { lua_pushnil(L); return 1; }

    // What it builds, repairs or helps with, or what its script set
    // (0x006cb0f0; SetFocus of a build task, DLL 0x101e171f).
    u32 focus_id = u->focus_entity_id();
    if (focus_id == 0) focus_id = u->build_target_id();
    if (focus_id == 0) focus_id = u->capture_target_id();
    if (focus_id == 0) { lua_pushnil(L); return 1; }

    auto* sim = get_sim(L);
    if (!sim) { lua_pushnil(L); return 1; }
    auto* target = sim->entity_registry().find(focus_id);
    if (!target || !target->is_unit() || target->lua_table_ref() < 0) {
        lua_pushnil(L);
        return 1;
    }
    lua_rawgeti(L, LUA_REGISTRYINDEX, target->lua_table_ref());
    return 1;
}

/// Unit:GetTargetEntity(): what the unit was ordered to attack, or attacks on its patrol or
/// guard, once it has closed in (exe 0x006cb640). Not what a weapon has picked by itself, and
/// nil at a place. It may be a prop.
static int unit_GetTargetEntity(lua_State* L) {
    const auto* u = check_unit(L);
    const auto* sim = get_sim(L);
    const auto attacked = u && sim ? u->attacked() : std::nullopt;
    const auto* target = attacked && attacked->entity != 0 && u->has_closed_in_on(*attacked)
                             ? sim->entity_registry().find(attacked->entity) : nullptr;
    if (target && target->lua_table_ref() >= 0)
        lua_rawgeti(L, LUA_REGISTRYINDEX, target->lua_table_ref());
    else
        lua_pushnil(L);
    return 1;
}

int unit_GetWorkProgress(lua_State* L) {
    auto* u = check_unit(L);
    lua_pushnumber(L, u ? u->work_progress() : 0);
    return 1;
}

static int unit_SetWorkProgress(lua_State* L) {
    auto* u = check_unit(L);
    if (u) u->set_work_progress(static_cast<f32>(lua_tonumber(L, 2)));
    return 0;
}

static int unit_IsCapturable(lua_State* L) {
    auto* u = check_unit(L);
    lua_pushboolean(L, u ? (u->capturable() ? 1 : 0) : 0);
    return 1;
}

static int unit_SetCapturable(lua_State* L) {
    auto* u = check_unit(L);
    if (u) u->set_capturable(lua_toboolean(L, 2) != 0);
    return 0;
}

/// Entity:GetParent(): what it is attached to, or itself (exe 0x006933c0). A transport
/// and a factory's pad are the same to it: FAF asks a factory that is given away whether
/// what it is building hangs on it, and builds that again for the new army.
static int entity_GetParent(lua_State* L) {
    auto* e = check_entity(L);
    if (!e || e->lua_table_ref() < 0) {
        lua_pushnil(L);
        return 1;
    }
    u32 id = e->is_unit() ? static_cast<sim::Unit*>(e)->transport_id() : 0;
    if (id == 0) id = e->parent_entity_id();
    auto* sim = get_sim(L);
    const auto* by = id != 0 && sim ? sim->entity_registry().find(id) : nullptr;
    lua_rawgeti(L, LUA_REGISTRYINDEX,
                by && by->lua_table_ref() >= 0 ? by->lua_table_ref() : e->lua_table_ref());
    return 1;
}

static int unit_GetCargo(lua_State* L) {
    auto* u = check_unit(L);
    auto* sim = get_sim(L);
    lua_newtable(L);
    if (!u || !sim) return 1;
    int idx = 1;
    for (u32 cargo_id : u->cargo_ids()) {
        auto* cargo = sim->entity_registry().find(cargo_id);
        if (cargo && cargo->lua_table_ref() >= 0) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, cargo->lua_table_ref());
            lua_rawseti(L, -2, idx++);
        }
    }
    return 1;
}

/// unit:ForceAltFootprint(bool), which FAF's patch adds: the ground it needs is that
/// of AltFootprint from now on, or again that of Footprint.
static int unit_ForceAltFootprint(lua_State* L) {
    auto* u = check_unit(L);
    if (!u) return 0;
    u->use_alt_footprint(lua_toboolean(L, 2) != 0);
    if (auto* sim = get_sim(L); sim && sim->pathfinder())
        sim->pathfinder()->clusters(u->footprint()); // so that they are being built
    return 0;
}

/// transport:TransportHasSpaceFor(target): is there a free place for a unit of this class (Moho
/// 0x101d3570)?
static int unit_TransportHasSpaceFor(lua_State* L) {
    auto* u = check_unit(L);
    if (!u) { lua_pushboolean(L, 0); return 1; }
    auto* sim = get_sim(L);
    auto* target_entity = check_entity(L, 2);
    if (sim && target_entity && target_entity->is_unit() &&
        u->has_attach_point_bones()) {
        const auto* target = static_cast<sim::Unit*>(target_entity);
        sim::Unit::TransportSlot probe;
        const bool ok = target->find_transport_slot(
            *u, sim->entity_registry(), probe);
        lua_pushboolean(L, ok ? 1 : 0);
        return 1;
    }
    // No slot model to consult (no bone data, or no target): the storage path.
    bool has_space = u->transport_capacity() > 0 &&
                     static_cast<i32>(u->cargo_ids().size()) < u->transport_capacity();
    lua_pushboolean(L, has_space ? 1 : 0);
    return 1;
}

/// carrier:TransportHasAvailableStorage() (Moho 0x101d46c0).
static int unit_TransportHasAvailableStorage(lua_State* L) {
    auto* u = check_unit(L);
    if (!u) { lua_pushboolean(L, 0); return 1; }
    lua_pushboolean(L, u->has_available_storage() ? 1 : 0);
    return 1;
}

/// carrier:AddUnitToStorage(unit). Raises an error when there is no room, before anything is
/// changed (exe 0x006d4450). Bones have no say.
static int unit_AddUnitToStorage(lua_State* L) {
    auto* u = check_unit(L);
    auto* cargo_entity = check_entity(L, 2);
    auto* sim = get_sim(L);
    if (!u || !cargo_entity || !cargo_entity->is_unit() || !sim) return 0;
    if (!u->has_available_storage()) {
        return luaL_error(L, "the carrier is full");
    }
    auto* cargo = static_cast<sim::Unit*>(cargo_entity);
    cargo->attach_to_transport(u, sim->entity_registry(), L,
                               /*storage=*/true);
    return 0;
}

static int unit_TransportDetachAllUnits(lua_State* L) {
    auto* u = check_unit(L);
    auto* sim = get_sim(L);
    if (!u || !sim) return 0;
    bool destroy = lua_toboolean(L, 2) != 0;
    u->let_all_go(destroy, *sim, L);
    return 0;
}

static int unit_SetSpeedMult(lua_State* L) {
    auto* u = check_unit(L);
    if (!u) return 0;
    f32 mult = static_cast<f32>(luaL_checknumber(L, 2));
    u->set_speed_mult(mult);
    return 0;
}

/// Raises an error as retail does (exe 0x005aeaf0) and never returns nil: one for something
/// that is no game object, one for an object that is gone. With nil the script would fail a
/// line later, in the wrong place.
static sim::Entity* check_entity_or_raise(lua_State* L, int idx = 1) {
    if (auto* e = check_entity(L, idx)) return e;
    raise_no_game_object(L, idx);
    return nullptr; // it does not return
}

static sim::Quaternion bone_world_orientation(const sim::Entity& entity,
                                              i32 bone_index) {
    const sim::Vector3 x = sim::entity_bone_world_axis(entity, bone_index, 0);
    const sim::Vector3 y = sim::entity_bone_world_axis(entity, bone_index, 1);
    const sim::Vector3 z = sim::entity_bone_world_axis(entity, bone_index, 2);
    const f32 rows[9] = {x.x, y.x, z.x, x.y, y.y,
                         z.y, x.z, y.z, z.z};
    return sim::rot_matrix_to_quat(rows);
}

// Entity:CreatePropAtBone(bone, blueprint) -> prop, at the bone's place and rotation (exe
// 0x00703090).
static int entity_CreatePropAtBone(lua_State* L) {
    auto* entity = check_entity_or_raise(L);
    auto* sim = get_sim(L);
    if (!sim) return luaL_error(L, "CreatePropAtBone: no sim state");

    const i32 bone = resolve_bone_index(entity, L, 2);
    const char* blueprint = luaL_checkstring(L, 3);
    const sim::Vector3 position = bone_world_position(entity, bone);
    const sim::Quaternion orientation =
        bone_world_orientation(*entity, bone);
    create_prop(L, *sim, blueprint, position.x, position.y, position.z,
                orientation);
    return 1;
}

// entity:CreateProjectile(blueprint, offX, offY, offZ, dirX, dirY, dirZ): an offset from the
// entity's position, and a direction, not a velocity.
// A shot begins somewhere, or there is none: the script gets an error that says whose it would
// have been.
static void raise_if_nowhere(lua_State* L, const sim::Entity& shooter,
                             const sim::Vector3& at) {
    if (std::isfinite(at.x + at.y + at.z)) return;
    luaL_error(L, "#%d '%s' of army %d cannot launch from (%f, %f, %f)",
               static_cast<int>(shooter.entity_id()), shooter.blueprint_id().c_str(),
               shooter.army(), at.x, at.y, at.z);
}

static int entity_CreateProjectile(lua_State* L) {
    // Raises for one that is gone: the scripts use the result without looking.
    auto* e = check_entity_or_raise(L);

    auto* sim = get_sim(L);
    if (!sim) return luaL_error(L, "CreateProjectile: no sim state");

    auto proj = std::make_unique<sim::Projectile>();
    proj->set_army(e->army());
    proj->launcher_id = e->entity_id();
    proj->set_lifetime(10.0f, sim->tick_count());

    // Any of the numbers may be nil.
    std::string bp_id;
    if (lua_type(L, 2) == LUA_TSTRING) {
        bp_id = lua_tostring(L, 2);
        std::transform(bp_id.begin(), bp_id.end(), bp_id.begin(),
                       [](unsigned char c) { return std::tolower(c); });
        proj->set_blueprint_id(bp_id);
        spdlog::debug("CreateProjectile: entity #{} bp='{}'", e->entity_id(), bp_id);
    }
    // Without a place, not even nil for one, the blueprint's is drawn (exe 0x00690bcc,
    // 0x00690d09).
    sim::Vector3 at = e->position();
    if (lua_isnoneornil(L, 3)) {
        const sim::Vector3 from =
            sim::drawn_projectile_place(L, bp_id, sim->entity_registry());
        at = {at.x + from.x, at.y + from.y, at.z + from.z};
    } else {
        const auto offset = [L](int arg) {
            return lua_isnumber(L, arg) ? static_cast<f32>(lua_tonumber(L, arg)) : 0;
        };
        at = {at.x + offset(3), at.y + offset(4), at.z + offset(5)};
    }
    raise_if_nowhere(L, *e, at);
    proj->set_position(at);
    // Without one the blueprint's is drawn (exe 0x00690e32..0x00690e4a).
    std::optional<sim::Vector3> launch_direction;
    if (lua_isnumber(L, 6) && lua_isnumber(L, 7) && lua_isnumber(L, 8)) {
        launch_direction = sim::Vector3{static_cast<f32>(lua_tonumber(L, 6)),
                                        static_cast<f32>(lua_tonumber(L, 7)),
                                        static_cast<f32>(lua_tonumber(L, 8))};
    }

    u32 proj_id = sim->entity_registry().register_entity(std::move(proj));
    if (sim::CombatTally::on()) sim::CombatTally::instance().made(proj_id, *e);
    auto* proj_ptr = static_cast<sim::Projectile*>(
        sim->entity_registry().find(proj_id));

    // Before its script runs, which has the last word. The arguments are a direction; the speed
    // is the blueprint's.
    sim::apply_projectile_blueprint_physics(
        L, *proj_ptr, proj_ptr->blueprint_id(), sim->entity_registry(),
        launch_direction);
    lua_newtable(L);
    int proj_tbl = lua_gettop(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, proj_ptr);
    lua_rawset(L, proj_tbl);

    lua_pushstring(L, "_entity_id");
    lua_pushnumber(L, proj_id);
    lua_rawset(L, proj_tbl);

    // Its own script class, or nothing would happen on impact. Death weapons come this way.
    const std::string& proj_bp = proj_ptr->blueprint_id();
    bool script_mt = !proj_bp.empty() &&
                     osc::lua::attach_projectile_script_class(L, proj_tbl, proj_bp);
    if (!script_mt)
        osc::lua::set_instance_metatable(L, proj_tbl, "projectile_methods",
                                         nullptr);

    // Before any script runs, which may ask for this projectile.
    lua_pushvalue(L, proj_tbl);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    proj_ptr->set_lua_table_ref(ref);
    if (script_mt) osc::lua::run_projectile_class_init(L, proj_tbl, proj_bp);
    lua_settop(L, proj_tbl);
    return 1;
}

// entity:CreateProjectileAtBone(blueprint, bone, dx, dy, dz) -> projectile. The blueprint is
// first.
static int entity_CreateProjectileAtBone(lua_State* L) {
    auto* e = check_entity_or_raise(L);

    auto* sim = get_sim(L);
    if (!sim) return luaL_error(L, "CreateProjectileAtBone: no sim state");
    i32 bone_idx = resolve_bone_index(e, L, 3);
    const sim::Vector3 at = bone_world_position(e, bone_idx);
    raise_if_nowhere(L, *e, at);

    auto proj = std::make_unique<sim::Projectile>();
    proj->set_army(e->army());
    proj->launcher_id = e->entity_id();
    proj->set_lifetime(10.0f, sim->tick_count());

    // The bone is argument 3 also when there is no blueprint.
    std::string bp_id;
    if (lua_type(L, 2) == LUA_TSTRING) {
        bp_id = lua_tostring(L, 2);
        std::transform(bp_id.begin(), bp_id.end(), bp_id.begin(),
                       [](unsigned char c) { return std::tolower(c); });
        proj->set_blueprint_id(bp_id);
    }

    proj->set_position(at);

    if (!bp_id.empty()) {
        spdlog::debug("CreateProjectileAtBone: entity #{} bone {} bp='{}'",
                      e->entity_id(), bone_idx, bp_id);
    }

    std::optional<sim::Vector3> launch_direction;
    if (lua_isnumber(L, 4) && lua_isnumber(L, 5) && lua_isnumber(L, 6)) {
        launch_direction = sim::Vector3{
            static_cast<f32>(lua_tonumber(L, 4)),
            static_cast<f32>(lua_tonumber(L, 5)),
            static_cast<f32>(lua_tonumber(L, 6))};
    }

    u32 proj_id = sim->entity_registry().register_entity(std::move(proj));
    if (sim::CombatTally::on()) sim::CombatTally::instance().made(proj_id, *e);
    auto* proj_ptr = static_cast<sim::Projectile*>(
        sim->entity_registry().find(proj_id));

    // Before its script runs, which has the last word.
    sim::apply_projectile_blueprint_physics(
        L, *proj_ptr, bp_id, sim->entity_registry(), launch_direction,
        sim::entity_bone_world_orientation(*e, bone_idx)); // exe 0x00691180

    lua_newtable(L);
    int proj_tbl = lua_gettop(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, proj_ptr);
    lua_rawset(L, proj_tbl);

    lua_pushstring(L, "_entity_id");
    lua_pushnumber(L, proj_id);
    lua_rawset(L, proj_tbl);

    const std::string& proj_bp = proj_ptr->blueprint_id();
    bool script_mt = !proj_bp.empty() &&
                     osc::lua::attach_projectile_script_class(L, proj_tbl, proj_bp);
    if (!script_mt)
        osc::lua::set_instance_metatable(L, proj_tbl, "projectile_methods",
                                         nullptr);

    lua_pushvalue(L, proj_tbl);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    proj_ptr->set_lua_table_ref(ref);
    if (script_mt) osc::lua::run_projectile_class_init(L, proj_tbl, proj_bp);
    lua_settop(L, proj_tbl);
    return 1;
}

// ShowBone(self, bone, recurse): with all bones below it, if the third argument is true.
static int unit_ShowBone(lua_State* L) {
    auto* u = check_unit(L);
    if (!u) return 0;
    i32 idx = resolve_bone_index(u, L, 2);
    u->show_bone(idx);
    if (lua_toboolean(L, 3) && u->bone_data()) {
        auto* bd = u->bone_data();
        std::vector<i32> to_process = {idx};
        while (!to_process.empty()) {
            i32 parent = to_process.back();
            to_process.pop_back();
            for (i32 i = 0; i < bd->bone_count(); i++) {
                if (bd->bones[static_cast<size_t>(i)].parent_index == parent) {
                    u->show_bone(i);
                    to_process.push_back(i);
                }
            }
        }
    }
    return 0;
}

// HideBone(self, bone, recurse), likewise.
static int unit_HideBone(lua_State* L) {
    auto* u = check_unit(L);
    if (!u) return 0;
    i32 idx = resolve_bone_index(u, L, 2);
    u->hide_bone(idx);
    if (lua_toboolean(L, 3) && u->bone_data()) {
        auto* bd = u->bone_data();
        std::vector<i32> to_process = {idx};
        while (!to_process.empty()) {
            i32 parent = to_process.back();
            to_process.pop_back();
            for (i32 i = 0; i < bd->bone_count(); i++) {
                if (bd->bones[static_cast<size_t>(i)].parent_index == parent) {
                    u->hide_bone(i);
                    to_process.push_back(i);
                }
            }
        }
    }
    return 0;
}

int entity_SetCustomName(lua_State* L) {
    auto* e = check_entity(L);
    if (e && lua_type(L, 2) == LUA_TSTRING)
        e->set_custom_name(lua_tostring(L, 2));
    return 0;
}

static sim::VizMode parse_viz_mode(lua_State* L, int arg) {
    if (lua_type(L, arg) != LUA_TSTRING) return sim::VizMode::INTEL;
    const char* s = lua_tostring(L, arg);
    if (std::strcmp(s, "Always") == 0) return sim::VizMode::ALWAYS;
    if (std::strcmp(s, "Never") == 0) return sim::VizMode::NEVER;
    return sim::VizMode::INTEL; // default and 'Intel'
}

int entity_SetVizToAllies(lua_State* L) {
    auto* e = check_entity(L); if (!e) return 0;
    e->set_viz_allies(parse_viz_mode(L, 2));
    return 0;
}
int entity_SetVizToEnemies(lua_State* L) {
    auto* e = check_entity(L); if (!e) return 0;
    e->set_viz_enemies(parse_viz_mode(L, 2));
    return 0;
}
int entity_SetVizToFocusPlayer(lua_State* L) {
    auto* e = check_entity(L); if (!e) return 0;
    e->set_viz_focus_player(parse_viz_mode(L, 2));
    return 0;
}
int entity_SetVizToNeutrals(lua_State* L) {
    auto* e = check_entity(L); if (!e) return 0;
    e->set_viz_neutrals(parse_viz_mode(L, 2));
    return 0;
}

f32 blueprint_scale(lua_State* L, const sim::Entity& e) {
    f32 own = 1.0f;
    const int top = lua_gettop(L);
    auto* store = LuaState::get_blueprint_store(L);
    if (const auto* entry = store ? store->find(e.blueprint_id()) : nullptr) {
        store->push_lua_table(*entry, L);
        for (const char* key : {"Display", "UniformScale"})
            if (lua_istable(L, -1)) {
                lua_pushstring(L, key);
                lua_rawget(L, -2);
            }
        if (lua_isnumber(L, -1) && lua_tonumber(L, -1) != 0) own = static_cast<f32>(lua_tonumber(L, -1));
    }
    lua_settop(L, top);
    return own;
}

/// What a script gives is the whole scale, in place of the blueprint's (exe 0x006975c5 writes where
/// 0x006a2436 has put UniformScale). Ours is a factor on that.
static void set_whole_scale(lua_State* L, sim::Entity& e, f32 x, f32 y, f32 z) {
    const f32 own = blueprint_scale(L, e);
    e.set_scale(x / own, y / own, z / own);
}

// Entity:SetScale(s) or (sx, sy, sz). Returns self, because the scripts chain the calls.
int entity_SetScale(lua_State* L) {
    auto* e = check_entity(L);
    if (e) {
        const f32 sx = static_cast<f32>(luaL_checknumber(L, 2));
        // Per-axis when the caller gives three, uniform when it gives one.
        const bool per_axis = lua_isnumber(L, 3) && lua_isnumber(L, 4);
        const f32 sy = per_axis ? static_cast<f32>(lua_tonumber(L, 3)) : sx;
        const f32 sz = per_axis ? static_cast<f32>(lua_tonumber(L, 4)) : sx;
        set_whole_scale(L, *e, sx, sy, sz);
    }
    lua_pushvalue(L, 1); // return self for chaining
    return 1;
}

// One number, and returns nothing, unlike SetScale (exe 0x00697500).
static int entity_SetDrawScale(lua_State* L) {
    auto* e = check_entity(L);
    if (e) {
        const f32 scale = static_cast<f32>(luaL_checknumber(L, 2));
        set_whole_scale(L, *e, scale, scale, scale);
    }
    return 0;
}

int entity_SetMesh(lua_State* L) {
    auto* e = check_entity(L); if (!e) return 0;
    if (lua_type(L, 2) == LUA_TSTRING)
        e->set_mesh_override(lua_tostring(L, 2));
    else
        e->set_mesh_override(""); // clear override
    return 0;
}

int entity_SetCollisionShape(lua_State* L) {
    auto* e = check_entity(L); if (!e) return 0;
    sim::CollisionShape shape;
    if (lua_type(L, 2) == LUA_TSTRING) {
        const char* type = lua_tostring(L, 2);
        if (std::strcmp(type, "Sphere") == 0) {
            shape.type = sim::CollisionShapeType::SPHERE;
            shape.cx = static_cast<f32>(luaL_optnumber(L, 3, 0));
            shape.cy = static_cast<f32>(luaL_optnumber(L, 4, 0));
            shape.cz = static_cast<f32>(luaL_optnumber(L, 5, 0));
            shape.sx = static_cast<f32>(luaL_optnumber(L, 6, 1)); // radius
        } else if (std::strcmp(type, "Box") == 0) {
            shape.type = sim::CollisionShapeType::BOX;
            shape.cx = static_cast<f32>(luaL_optnumber(L, 3, 0));
            shape.cy = static_cast<f32>(luaL_optnumber(L, 4, 0));
            shape.cz = static_cast<f32>(luaL_optnumber(L, 5, 0));
            shape.sx = static_cast<f32>(luaL_optnumber(L, 6, 1));
            shape.sy = static_cast<f32>(luaL_optnumber(L, 7, 1));
            shape.sz = static_cast<f32>(luaL_optnumber(L, 8, 1));
        }
    }
    e->set_collision_shape(shape);
    return 0;
}

static int entity_RevertCollisionShape(lua_State* L) {
    auto* e = check_entity(L); if (!e) return 0;
    auto* sim = get_sim(L);
    if (sim && e->is_unit())
        revert_unit_collision_shape(L, *sim, *static_cast<sim::Unit*>(e));
    return 0;
}

static int entity_SetParentOffset(lua_State* L) {
    auto* e = check_entity(L); if (!e) return 0;
    sim::Vector3 off;
    if (lua_istable(L, 2)) {
        lua_pushnumber(L, 1); lua_rawget(L, 2);
        off.x = static_cast<f32>(lua_tonumber(L, -1)); lua_pop(L, 1);
        lua_pushnumber(L, 2); lua_rawget(L, 2);
        off.y = static_cast<f32>(lua_tonumber(L, -1)); lua_pop(L, 1);
        lua_pushnumber(L, 3); lua_rawget(L, 2);
        off.z = static_cast<f32>(lua_tonumber(L, -1)); lua_pop(L, 1);
    } else {
        off.x = static_cast<f32>(luaL_optnumber(L, 2, 0));
        off.y = static_cast<f32>(luaL_optnumber(L, 3, 0));
        off.z = static_cast<f32>(luaL_optnumber(L, 4, 0));
    }
    e->set_parent_offset(off);
    return 0;
}

/// The bone that something is attached at. -1 is the middle of the body and -2 its origin
/// (attached_place); no bone at all is -1. On one that is not there the original raises an
/// error (exe 0x00699010); ours takes the root, as everywhere.
static i32 attach_bone(const sim::Entity* e, lua_State* L, int arg) {
    if (lua_isnoneornil(L, arg)) return -1;
    if (lua_type(L, arg) == LUA_TNUMBER) {
        const auto bone = static_cast<i32>(lua_tonumber(L, arg));
        if (bone == -1 || bone == -2) return bone;
    }
    return resolve_bone_index(e, L, arg);
}

static int entity_AttachTo(lua_State* L) {
    auto* self = check_entity(L); if (!self) return 0;
    auto* parent = check_entity(L, 2); if (!parent) return 0;
    const i32 bone = attach_bone(parent, L, 3);
    if (self->parent_entity_id()) {
        auto* sim = get_sim(L);
        if (sim) {
            auto* old = sim->entity_registry().find(self->parent_entity_id());
            if (old) old->remove_child(self->entity_id());
        }
    }
    self->set_parent(parent->entity_id(), bone);
    parent->add_child(self->entity_id(), bone);
    if (self->is_unit()) static_cast<sim::Unit*>(self)->hear_attached(L);
    return 0;
}

static int entity_AttachBoneTo(lua_State* L) {
    auto* self = check_entity(L); if (!self) return 0;
    const i32 self_bone = attach_bone(self, L, 2);
    auto* parent = check_entity(L, 3); if (!parent) return 0;
    const i32 parent_bone = attach_bone(parent, L, 4);
    if (self->parent_entity_id()) {
        auto* sim = get_sim(L);
        if (sim) {
            auto* old = sim->entity_registry().find(self->parent_entity_id());
            if (old) old->remove_child(self->entity_id());
        }
    }
    self->set_parent(parent->entity_id(), parent_bone, self_bone);
    parent->add_child(self->entity_id(), parent_bone);
    if (self->is_unit()) static_cast<sim::Unit*>(self)->hear_attached(L);
    return 0;
}

static int entity_AttachBoneToEntityBone(lua_State* L) {
    // self:AttachBoneToEntityBone(selfBone, otherEntity, otherBone, flag) (exe 0x0063b9d0).
    auto* self = check_entity(L); if (!self) return 0;
    const i32 self_bone = resolve_bone_index(self, L, 2);
    auto* other = check_entity(L, 3); if (!other) return 0;
    const i32 other_bone = resolve_bone_index(other, L, 4);
    (void)lua_toboolean(L, 5); // ballistic flag: no separate state yet
    if (other->parent_entity_id()) {
        auto* sim = get_sim(L);
        if (sim) {
            auto* old = sim->entity_registry().find(other->parent_entity_id());
            if (old) old->remove_child(other->entity_id());
        }
    }
    other->set_parent(self->entity_id(), self_bone, other_bone);
    self->add_child(other->entity_id(), self_bone);
    if (other->is_unit()) static_cast<sim::Unit*>(other)->hear_attached(L);
    return 0;
}

/// An aircraft flies on from there; what goes on the ground falls, unless the script
/// says not to, as for what a factory has built.
static void come_off(lua_State* L, sim::Entity& child, sim::Entity& parent, bool skip_ballistic) {
    parent.remove_child(child.entity_id());
    child.clear_parent();
    if (!child.is_unit()) return;
    auto& unit = static_cast<sim::Unit&>(child);
    if (unit.is_air_unit()) unit.navigator().release_air_attachment(unit, parent.orientation());
    else if (!skip_ballistic && unit.is_mobile()) unit.begin_fall(L);
}

static int entity_DetachFrom(lua_State* L) {
    auto* self = check_entity(L); if (!self) return 0;
    // Off a transport. Its script asks this for cargo that has been killed.
    if (self->is_unit() && static_cast<sim::Unit*>(self)->is_loaded()) {
        auto& unit = static_cast<sim::Unit&>(*self);
        auto* sim = get_sim(L);
        const auto* t = sim ? sim->entity_registry().find(unit.transport_id()) : nullptr;
        if (t && t->is_unit() && !unit.storage_engaged() &&
            static_cast<const sim::Unit*>(t)->is_air_transport()) {
            unit.drop_from_transport(sim->entity_registry(), L);
            return 0;
        }
    }
    if (self->parent_entity_id()) {
        auto* sim = get_sim(L);
        if (sim) {
            auto* parent = sim->entity_registry().find(self->parent_entity_id());
            if (parent) {
                come_off(L, *self, *parent, lua_toboolean(L, 2) != 0);
                return 0;
            }
        }
        self->clear_parent();
    }
    return 0;
}

static int entity_DetachAll(lua_State* L) {
    auto* self = check_entity(L); if (!self) return 0;
    i32 bone = -1;
    if (lua_type(L, 2) == LUA_TNUMBER)
        bone = static_cast<i32>(lua_tonumber(L, 2));
    else if (lua_type(L, 2) == LUA_TSTRING)
        bone = resolve_bone_index(self, L, 2);

    auto* sim = get_sim(L);
    if (!sim) return 0;

    auto children_copy = self->children();
    for (auto& c : children_copy) {
        if (bone >= 0 && c.bone != bone) continue;
        auto* child = sim->entity_registry().find(c.entity_id);
        if (child) come_off(L, *child, *self, lua_toboolean(L, 3) != 0);
        else self->remove_child(c.entity_id);
    }
    return 0;
}

static int entity_ShakeCamera(lua_State* L) {
    auto* e = check_entity(L); if (!e) return 0;
    auto* sim = get_sim(L); if (!sim) return 0;
    sim::CameraShakeEvent ev;
    ev.x = e->position().x;
    ev.z = e->position().z;
    ev.radius    = static_cast<f32>(luaL_optnumber(L, 2, 30));
    ev.max_shake = static_cast<f32>(luaL_optnumber(L, 3, 1));
    ev.min_shake = static_cast<f32>(luaL_optnumber(L, 4, 0));
    ev.duration  = static_cast<f32>(luaL_optnumber(L, 5, 0.5));
    sim->add_camera_shake(ev);
    return 0;
}

static int entity_SetUnSelectable(lua_State* L) {
    auto* e = check_entity(L); if (!e) return 0;
    const bool on = lua_toboolean(L, 2) != 0;
    if (e->unselectable() && !on && !faf_waits_for_its_panels())
        e->request_ui_refresh(sim::Entity::UiRefresh::AsNew);
    e->set_unselectable(on);
    return 0;
}

// AddThreadScroller(sideDist, scrollMult) and AddPingPongScroller(eight numbers) move the
// texture of a tread or a panel, RemoveScroller ends it. All arguments are required, and all
// three return one value (exe 0x00697cf0, 0x006982d0).
static int entity_AddThreadScroller(lua_State* L) {
    auto* e = check_entity(L); if (!e) return 0;
    const f32 params[2] = {
        static_cast<f32>(luaL_checknumber(L, 2)),
        static_cast<f32>(luaL_checknumber(L, 3)),
    };
    e->set_scroller(sim::ScrollerState::Kind::TREAD, params, 2);
    lua_pushboolean(L, 1);
    return 1;
}

static int entity_AddPingPongScroller(lua_State* L) {
    auto* e = check_entity(L); if (!e) return 0;
    const f32 params[8] = {
        static_cast<f32>(luaL_checknumber(L, 2)),
        static_cast<f32>(luaL_checknumber(L, 3)),
        static_cast<f32>(luaL_checknumber(L, 4)),
        static_cast<f32>(luaL_checknumber(L, 5)),
        static_cast<f32>(luaL_checknumber(L, 6)),
        static_cast<f32>(luaL_checknumber(L, 7)),
        static_cast<f32>(luaL_checknumber(L, 8)),
        static_cast<f32>(luaL_checknumber(L, 9)),
    };
    e->set_scroller(sim::ScrollerState::Kind::PINGPONG, params, 8);
    lua_pushboolean(L, 1);
    return 1;
}

static int entity_RemoveScroller(lua_State* L) {
    auto* e = check_entity(L); if (!e) return 0;
    e->clear_scroller();
    lua_pushboolean(L, 1);
    return 1;
}

// Entity:RequestRefreshUI(): the unit's panel asks anew if it is selected (exe 0x00692570).
static int entity_RequestRefreshUI(lua_State* L) {
    if (auto* e = check_entity(L)) e->request_ui_refresh();
    return 0;
}

// Defined below, with cloak and stealth.
// clang-format off
static int entity_InitIntel(lua_State* L);
static int entity_IsIntelEnabled(lua_State* L);
static int entity_GetIntelRadius(lua_State* L);
static int entity_SetIntelRadius(lua_State* L);
static int entity_EnableIntel(lua_State* L);
static int entity_DisableIntel(lua_State* L);

// unit:GetVelocity() -> x, y, z, in ogrids a tick: what the unit really moved, not the
// velocity of its motor. The scripts multiply by 10.
static int unit_GetVelocity(lua_State* L) {
    const auto* u = check_unit(L);
    const auto v = u ? u->tick_velocity() : sim::Vector3{};
    lua_pushnumber(L, v.x); lua_pushnumber(L, v.y); lua_pushnumber(L, v.z);
    return 3;
}

// entity:FallDown() -> a handle with Whack. The motor itself is the prop's. Never nil, not even
// for a prop that is gone: vanilla's trees call this right after they have destroyed
// themselves, and Whack does nothing then. Retail always returns one as well (exe 0x0069c090).
static int entity_FallDown(lua_State* L) {
    auto* e = check_entity(L);
    auto* prop = (e && e->is_prop()) ? static_cast<sim::Prop*>(e) : nullptr;

    if (prop) prop->ensure_fall_motor();

    push_instance(L, "MotorFallDown", nullptr, prop,
                  static_cast<double>(sim::SimState::sim_generation()));
    if (prop) {
        lua_pushstring(L, "_entity_id");
        lua_pushnumber(L, prop->entity_id());
        lua_rawset(L, -3);
    }
    return 1;
}

// entity:SinkAway(displacement), ogrids a tick.
static int entity_SinkAway(lua_State* L) {
    auto* e = check_entity(L);
    if (e) {
        e->add_sink_away_motor(
            static_cast<f32>(luaL_checknumber(L, 2)));
    }
    return 0;
}

// MotorFallDown:Whack(nx, ny, nz, f, dobreak). ny is read and not used, as in retail (exe
// 0x0069c230): a tree tips about a level axis.
static int motor_fall_down_Whack(lua_State* L) {
    auto* e = check_entity(L);
    if (!e || !e->is_prop()) return 0;
    static_cast<sim::Prop*>(e)->whack_fall_motor(
        static_cast<f32>(luaL_checknumber(L, 2)),
        static_cast<f32>(luaL_checknumber(L, 4)),
        static_cast<f32>(luaL_checknumber(L, 5)),
        lua_toboolean(L, 6) != 0);
    return 0;
}

const MethodEntry motor_fall_down_methods[] = {
    {"Whack", motor_fall_down_Whack},
    {nullptr, nullptr},
};

const MethodEntry entity_methods[] = {
    // The rows with a contract check their number of arguments.
    {"GetPosition", entity_GetPosition, entity_stack_range(1, 2),
     "self[, bone] -> world-position vector"},
    {"GetPositionXYZ", entity_GetPositionXYZ, entity_stack_range(1, 2),
     "self[, bone] -> three world-position numbers"},
    {"SetPosition", entity_SetPosition, entity_stack_range(2, 3),
     "self, vector[, warp] sets world position"},
    {"GetOrientation", entity_GetOrientation, entity_stack_count(1),
     "self -> orientation quaternion"},
    {"SetOrientation", entity_SetOrientation, entity_stack_count(3),
     "self, quaternion, immediate sets orientation"},
    {"GetHealth", entity_GetHealth, entity_stack_count(1),
     "self -> current health"},
    {"SetHealth", entity_SetHealth, entity_stack_count(3),
     "self, instigator, health sets current health"},
    {"GetMaxHealth", entity_GetMaxHealth, entity_stack_count(1),
     "self -> maximum health"},
    {"SetMaxHealth", entity_SetMaxHealth, entity_stack_count(2),
     "self, health sets maximum health"},
    {"AdjustHealth", entity_AdjustHealth, entity_stack_count(3),
     "self, instigator, delta adjusts health"},
    {"GetEntityId", entity_GetEntityId, entity_stack_count(1),
     "self -> stable entity identifier"},
    {"GetArmy", entity_GetArmy, entity_stack_count(1),
     "self -> owning army index"},
    {"GetAIBrain", entity_GetAIBrain, entity_stack_count(1),
     "self -> owning army brain"},
    {"GetBlueprint", entity_GetBlueprint, entity_stack_count(1),
     "self -> blueprint table"},
    {"GetFractionComplete", entity_GetFractionComplete,
     entity_stack_count(1), "self -> construction fraction"},
    {"SetAmbientSound", entity_SetAmbientSound, entity_stack_count(3),
     "self, detail cue, rumble cue sets ambient sound"},
    {"Destroy", entity_Destroy, entity_stack_count(1),
     "self destroys the entity"},
    {"BeenDestroyed", entity_BeenDestroyed, entity_stack_count(1),
     "self -> destruction state"},
    {"FallDown", entity_FallDown, entity_stack_count(1),
     "self -> fall-down motor"},
    {"SinkAway", entity_SinkAway, entity_stack_count(2),
     "self, displacement-per-tick starts sink motor"},
    {"GetBoneCount", entity_GetBoneCount, entity_stack_count(1),
     "self -> model bone count"},
    {"GetBoneName", entity_GetBoneName, entity_stack_count(2),
     "self, bone-index -> bone name"},
    {"IsValidBone", entity_IsValidBone, entity_stack_range(2, 3),
     "self, bone[, allow-root] -> validity"},
    {"GetCollisionExtents", entity_GetCollisionExtents,
     entity_stack_count(1), "self -> world-space Min and Max vectors"},
    {"SetCollisionShape", entity_SetCollisionShape,
     entity_stack_range(2, 8), "self, shape[, dimensions] sets collision body"},
    {"SetDrawScale", entity_SetDrawScale, entity_stack_count(2),
     "self, scalar sets uniform draw scale"},
    {"SetMesh", entity_SetMesh, entity_stack_range(2, 3),
     "self, mesh[, keep-blueprint] sets mesh"},
    {"SetScale", entity_SetScale,
     entity_stack_count(2) | entity_stack_count(4),
     "self, scalar or xyz scale -> self"},
    {"SetParentOffset", entity_SetParentOffset, entity_stack_count(2),
     "self, vector sets parent offset"},
    {"SetVizToAllies", entity_SetVizToAllies, entity_stack_count(2),
     "self, visible sets ally visibility"},
    {"SetVizToEnemies", entity_SetVizToEnemies, entity_stack_count(2),
     "self, visible sets enemy visibility"},
    {"SetVizToFocusPlayer", entity_SetVizToFocusPlayer,
     entity_stack_count(2), "self, visible sets focus-player visibility"},
    {"SetVizToNeutrals", entity_SetVizToNeutrals, entity_stack_count(2),
     "self, visible sets neutral visibility"},
    {"ShakeCamera", entity_ShakeCamera, entity_stack_count(5),
     "self, radius, max, min, duration queues shake"},
    {"AttachBoneTo", entity_AttachBoneTo, entity_stack_count(4),
     "self, own-bone, parent, parent-bone attaches"},
    {"AttachBoneToEntityBone", entity_AttachBoneToEntityBone,
     entity_stack_count(5), "self, own-bone, entity, entity-bone, flag attaches"},
    {"AttachTo", entity_AttachTo, entity_stack_count(3),
     "self, parent, parent-bone attaches root"},
    {"DetachFrom", entity_DetachFrom, entity_stack_range(1, 2),
     "self[, preserve-world] detaches from parent"},
    {"DetachAll", entity_DetachAll, entity_stack_range(2, 3),
     "self, bone[, preserve-world] detaches children"},
    {"GetBoneDirection", entity_GetBoneDirection, entity_stack_count(2),
     "self, bone -> posed world direction"},
    {"CreateProjectile", entity_CreateProjectile, entity_stack_range(2, 63),
     "self, blueprint[, offset and direction]; extras truncated"},
    {"CreateProjectileAtBone", entity_CreateProjectileAtBone,
     entity_stack_count(3), "self, blueprint, bone -> projectile"},
    {"CreatePropAtBone", entity_CreatePropAtBone, entity_stack_count(3),
     "self, bone, blueprint -> prop at posed transform"},
    {"PlaySound", entity_PlaySound, entity_stack_count(2),
     "self, cue plays entity sound"},
    // No shipped script calls it.
    {"AddManualScroller",       stub_noop},
    {"AddPingPongScroller", entity_AddPingPongScroller,
     entity_stack_count(9), "self plus eight ping-pong scroller numbers"},
    {"AddThreadScroller", entity_AddThreadScroller, entity_stack_count(3),
     "self, speed, multiplier starts tread scroller"},
    {"RemoveScroller", entity_RemoveScroller, entity_stack_count(1),
     "self removes active texture scroller"},
    {"RequestRefreshUI", entity_RequestRefreshUI, entity_stack_count(1),
     "self marks selected-unit UI dirty"},
    {"InitIntel", entity_InitIntel, entity_stack_range(3, 4),
     "self, army, type[, radius] initializes intel"},
    {"IsIntelEnabled", entity_IsIntelEnabled, entity_stack_count(2),
     "self, intel-type -> enabled state"},
    {"GetIntelRadius", entity_GetIntelRadius, entity_stack_count(2),
     "self, intel-type -> radius"},
    {"SetIntelRadius", entity_SetIntelRadius, entity_stack_count(3),
     "self, intel-type, radius updates intel"},
    {"EnableIntel", entity_EnableIntel, entity_stack_count(2),
     "self, intel-type enables intel"},
    {"DisableIntel", entity_DisableIntel, entity_stack_count(2),
     "self, intel-type disables intel"},
    {"GetParent", entity_GetParent, entity_stack_count(1),
     "self -> attached parent or nil"},
    {"GetHeading", entity_GetHeading, entity_stack_count(1),
     "self -> yaw heading in radians"},
    {"Kill", entity_Kill, entity_stack_range(1, 4),
     "self[, instigator, damage-type, overkill] kills entity"},
    {nullptr, nullptr},
};

// A table with _c_object and the navigator's methods.
static int unit_GetNavigator(lua_State* L) {
    auto* unit = check_unit(L);
    if (!unit) { lua_pushnil(L); return 1; }

    lua_newtable(L);
    int nav_tbl = lua_gettop(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, &unit->navigator());
    lua_rawset(L, nav_tbl);
    lua_pushstring(L, "_c_unit");
    lua_pushlightuserdata(L, unit);
    lua_rawset(L, nav_tbl);
    lua_pushstring(L, "_c_owner_id");
    lua_pushnumber(L, unit->entity_id());
    lua_rawset(L, nav_tbl);
    lua_pushstring(L, "_c_sim_gen");
    lua_pushnumber(L, sim::SimState::sim_generation());
    lua_rawset(L, nav_tbl);

    osc::lua::set_instance_metatable(L, nav_tbl, "navigator_methods", nullptr);
    return 1;
}

static int unit_IsMoving(lua_State* L) {
    auto* unit = check_unit(L);
    lua_pushboolean(L, unit && unit->is_moving() ? 1 : 0);
    return 1;
}

/// Unit:GetCommandQueue() -> the orders, with the fields that FAF's patch gives them: the
/// number of the command, its point, and its target and blueprint if it has one. Vanilla only
/// counts them. The interface's method of this name answers something else (ui_user_unit.cpp).
static int unit_GetCommandQueue(lua_State* L) {
    auto* unit = check_unit(L);
    lua_newtable(L);
    if (!unit) return 1;
    int idx = 1;
    for (const auto& cmd : unit->command_queue()) {
        lua_newtable(L);
        const auto number = [&](const char* key, f64 value) {
            lua_pushstring(L, key);
            lua_pushnumber(L, value);
            lua_rawset(L, -3);
        };
        number("commandType", sim::describe_command(cmd).number);
        number("x", cmd.target_pos.x);
        number("y", cmd.target_pos.y);
        number("z", cmd.target_pos.z);
        if (cmd.target_id != 0) {
            lua_pushstring(L, "targetId");
            push_entity_id(L, cmd.target_id);
            lua_rawset(L, -3);
        }
        // The commander's upgrade keeps its name there; that is no blueprint.
        if (!cmd.blueprint_id.empty() && cmd.type != sim::CommandType::Enhance) {
            lua_pushstring(L, "blueprintId");
            lua_pushstring(L, cmd.blueprint_id.c_str());
            lua_rawset(L, -3);
        }
        lua_rawseti(L, -2, idx++);
    }
    return 1;
}

/// Unit:SetStrategicUnderlay(name): "" takes it away.
static int unit_SetStrategicUnderlay(lua_State* L) {
    const char* name = luaL_checkstring(L, 2);
    if (auto* unit = check_unit(L)) unit->set_strategic_underlay(name);
    return 0;
}

/// The unit's blip, or nil while the army does not have it. An army has no blips
/// of its own units (exe 0x005c7b45). A building it has seen keeps its blip
/// when it is gone, until somebody looks.
static int unit_GetBlip(lua_State* L) {
    auto* sim = get_sim(L);
    const int army = lua_isnumber(L, 2)
                         ? static_cast<int>(lua_tonumber(L, 2)) - 1
                         : -1;
    auto* e = check_entity(L);
    const osc::u32 id =
        e ? e->entity_id() : handle_entity_id(L, 1);
    if (!sim || army < 0 ||
        !sim->get_blip_snapshot(id, static_cast<osc::u32>(army))) {
        lua_pushnil(L);
        return 1;
    }
    sim->push_blip(L, id);
    return 1;
}

static int nav_SetGoal(lua_State* L) {
    auto* unit = check_owner_unit(L);
    if (!unit) return 0;
    auto* nav = check_navigator(L);
    if (!nav) return 0;
    if (!lua_istable(L, 2)) return 0;
    sim::Vector3 pos;
    lua_pushnumber(L, 1);
    lua_gettable(L, 2);
    pos.x = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    lua_pushnumber(L, 2);
    lua_gettable(L, 2);
    pos.y = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    lua_pushnumber(L, 3);
    lua_gettable(L, 2);
    pos.z = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    nav->set_goal(pos);
    return 0;
}

static int nav_AbortMove(lua_State* L) {
    auto* unit = check_owner_unit(L);
    if (!unit) return 0;
    auto* nav = check_navigator(L);
    if (nav) nav->abort_move();
    return 0;
}

/// navigator:GetCurrentTargetPos(): where it steers for, on the surface there (Moho
/// 0x10194ca0).
static int nav_GetCurrentTargetPos(lua_State* L) {
    const auto* unit = check_owner_unit(L);
    const auto* nav = check_navigator(L);
    if (!unit || !nav) {
        lua_pushnil(L);
        return 1;
    }
    auto at = nav->current_target();
    if (const auto* sim = get_sim(L)) at.y = sim->surface_height(at.x, at.z);
    push_vector3(L, at);
    return 1;
}

/// The unit script's own class for this weapon, self.Weapons[label], or the base class. False
/// and nothing on the stack if there is none.
static bool push_weapon_script_class(lua_State* L, sim::Unit* unit,
                                     const std::string& label) {
    if (unit->lua_table_ref() < 0) return false;
    lua_rawgeti(L, LUA_REGISTRYINDEX, unit->lua_table_ref());
    int u_tbl = lua_gettop(L);
    lua_pushstring(L, "GetWeaponClass");
    lua_gettable(L, u_tbl);
    if (!lua_isfunction(L, -1)) { lua_pop(L, 2); return false; }
    lua_pushvalue(L, u_tbl);
    lua_pushstring(L, label.c_str());
    if (lua_pcall(L, 2, 1, 0) != 0) {
        spdlog::warn("{} GetWeaponClass('{}') error: {}", unit->blueprint_id(),
                     label, lua_tostring(L, -1));
        lua_pop(L, 2);
        return false;
    }
    if (!lua_istable(L, -1)) { lua_pop(L, 2); return false; }
    lua_remove(L, u_tbl); // leave only the class
    return true;
}

/// The weapon's table, made on the first call. Pushes one value.
static void push_weapon_wrapper(lua_State* L, sim::Unit* unit,
                                sim::Weapon* weapon) {
    if (weapon->lua_table_ref >= 0) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, weapon->lua_table_ref);
        return;
    }

    lua_newtable(L);
    int w_tbl = lua_gettop(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, weapon);
    lua_rawset(L, w_tbl);
    lua_pushstring(L, "_c_unit");
    lua_pushlightuserdata(L, unit);
    lua_rawset(L, w_tbl);
    lua_pushstring(L, "_c_owner_id");
    lua_pushnumber(L, unit->entity_id());
    lua_rawset(L, w_tbl);
    lua_pushstring(L, "_c_sim_gen");
    lua_pushnumber(L, sim::SimState::sim_generation());
    lua_rawset(L, w_tbl);
    // Scripts read weapon.Label as a field.
    lua_pushstring(L, "Label");
    lua_pushstring(L, weapon->label.c_str());
    lua_rawset(L, w_tbl);
    // Weapon:__init sets self.unit, but the class is not called here.
    if (unit->lua_table_ref() >= 0) {
        lua_pushstring(L, "unit");
        lua_rawgeti(L, LUA_REGISTRYINDEX, unit->lua_table_ref());
        lua_rawset(L, w_tbl);
    }

    // The unit script's class if it has one, else the base class, else only the engine's
    // methods.
    if (push_weapon_script_class(L, unit, weapon->label)) {
        lua_setmetatable(L, w_tbl);
    } else {
        osc::lua::set_instance_metatable(L, w_tbl, "weapon_methods",
                                         "__weapon_class");
    }

    lua_pushvalue(L, w_tbl);
    weapon->lua_table_ref = luaL_ref(L, LUA_REGISTRYINDEX);
}

// Every weapon gets its table and its OnCreate while the unit is created, before the unit's
// own: only that sets up the turret. The reference is stored first, so that GetWeapon from
// inside gives the same table.
void create_unit_weapon_objects(lua_State* L, sim::Unit* unit) {
    if (!unit || unit->destroyed()) return;
    for (i32 i = 0; i < unit->weapon_count(); ++i) {
        auto* weapon = unit->get_weapon(i);
        if (!weapon) continue;

        push_weapon_wrapper(L, unit, weapon);
        int w_tbl = lua_gettop(L);
        lua_pushstring(L, "OnCreate");
        lua_gettable(L, w_tbl);
        if (lua_isfunction(L, -1)) {
            lua_pushvalue(L, w_tbl);
            if (lua_pcall(L, 1, 0, 0) != 0) {
                spdlog::warn("Weapon OnCreate error ({} '{}'): {}",
                             unit->blueprint_id(), weapon->label,
                             lua_tostring(L, -1));
                lua_pop(L, 1);
            }
        } else {
            lua_pop(L, 1);
            spdlog::warn("Weapon '{}' on {} has no OnCreate — no turret "
                         "manipulator, no target/priority setup",
                         weapon->label, unit->blueprint_id());
        }
        lua_pop(L, 1); // wrapper

        // OSC_AIMCENSUS logs which weapons have a turret in the blueprint, in the scripts and
        // here.
        static const bool aim_census = std::getenv("OSC_AIMCENSUS") != nullptr;
        if (aim_census) {
            spdlog::info("AIMCENSUS weapon bp={} label='{}' turreted={} "
                         "aimManip={} fireControl='{}'",
                         unit->blueprint_id(), weapon->label,
                         weapon->turreted ? 1 : 0, weapon->aim_manip ? 1 : 0,
                         weapon->fire_control);
        }
    }
}

// 1-based.
static int unit_GetWeapon(lua_State* L) {
    auto* unit = check_unit(L);
    if (!unit) { lua_pushnil(L); return 1; }

    i32 idx = static_cast<i32>(luaL_checknumber(L, 2)) - 1; // 1→0-based
    auto* weapon = unit->get_weapon(idx);
    if (!weapon) { lua_pushnil(L); return 1; }

    // Built with the unit, unless a script asks before that (OnPreCreate).
    push_weapon_wrapper(L, unit, weapon);
    return 1;
}

static int unit_SetProductionPerSecondEnergy(lua_State* L) {
    auto* u = check_unit(L);
    if (u) u->economy().production_energy = lua_tonumber(L, 2);
    return 0;
}

static int unit_SetProductionPerSecondMass(lua_State* L) {
    auto* u = check_unit(L);
    if (u) u->economy().production_mass = lua_tonumber(L, 2);
    return 0;
}

static int unit_SetConsumptionPerSecondEnergy(lua_State* L) {
    auto* u = check_unit(L);
    if (u) u->economy().consumption_energy = std::max<f64>(0.0, lua_tonumber(L, 2)); // exe 0x006d0b09
    return 0;
}

static int unit_SetConsumptionPerSecondMass(lua_State* L) {
    auto* u = check_unit(L);
    if (u) u->economy().consumption_mass = std::max<f64>(0.0, lua_tonumber(L, 2)); // exe 0x006d0969
    return 0;
}

static int unit_GetProductionPerSecondEnergy(lua_State* L) {
    auto* u = check_unit(L);
    lua_pushnumber(L, u ? u->economy().production_energy : 0);
    return 1;
}

static int unit_GetProductionPerSecondMass(lua_State* L) {
    auto* u = check_unit(L);
    lua_pushnumber(L, u ? u->economy().production_mass : 0);
    return 1;
}

static int unit_GetConsumptionPerSecondEnergy(lua_State* L) {
    auto* u = check_unit(L);
    lua_pushnumber(L, u ? u->economy().consumption_energy : 0);
    return 1;
}

static int unit_GetConsumptionPerSecondMass(lua_State* L) {
    auto* u = check_unit(L);
    lua_pushnumber(L, u ? u->economy().consumption_mass : 0);
    return 1;
}

// UserUnit:GetEconData() -> what the unit makes and uses, for the panels of the selection (exe
// 0x008caf00). With what a silo asks for and takes.
int unit_GetEconData(lua_State* L) {
    auto* u = check_unit(L);
    if (!u) {
        lua_pushnil(L);
        return 1;
    }
    const auto& e = u->economy();
    lua_newtable(L);
    auto set_num = [&](const char* key, f64 v) {
        lua_pushstring(L, key);
        lua_pushnumber(L, v);
        lua_rawset(L, -3);
    };
    const auto asks = u->shown_requested(), takes = u->shown_consumed();
    set_num("energyConsumed", takes[0]);
    set_num("energyProduced", e.made(e.production_energy) + e.reclaim_energy);
    set_num("energyRequested", asks[0]);
    set_num("massConsumed", takes[1]);
    set_num("massProduced", e.made(e.production_mass) + e.reclaim_mass);
    set_num("massRequested", asks[1]);
    return 1;
}

static int unit_SetConsumptionActive(lua_State* L) {
    auto* u = check_unit(L);
    if (!u) return 0;
    auto& econ = u->economy();
    const bool on = lua_toboolean(L, 2) != 0;
    if (auto* sim = get_sim(L); sim && !on && sim->grants_in_hand())
        if (auto* brain = sim->get_army(u->army())) brain->take_back(econ);
    econ.consumption_active = on;
    return 0;
}

static int unit_SetProductionActive(lua_State* L) {
    auto* u = check_unit(L);
    if (u) u->economy().production_active = lua_toboolean(L, 2) != 0;
    return 0;
}

// SetMaintenanceConsumptionActive and its like are the scripts' own: they add the maintenance
// to the one rate that is set here. Nothing of that is for the engine to add again.

static int unit_SetBuildRate(lua_State* L) {
    auto* u = check_unit(L);
    if (u) u->set_build_rate(static_cast<f32>(lua_tonumber(L, 2)));
    return 0;
}

// Where the first order of a factory's products goes, or nil (exe 0x006d7167,
// 0x006d71be).
static int unit_GetRallyPoint(lua_State* L) {
    auto* u = check_unit(L);
    if (!u || u->factory_orders().empty()) {
        lua_pushnil(L);
        return 1;
    }
    push_vector3(L, u->factory_orders().front().target_pos);
    return 1;
}

/// Bits 0 to 8; -1 for an unknown name.
static i32 toggle_cap_to_bit(const char* name) {
    if (std::strcmp(name, "RULEUTC_ShieldToggle") == 0) return 0;
    if (std::strcmp(name, "RULEUTC_WeaponToggle") == 0) return 1;
    if (std::strcmp(name, "RULEUTC_JammingToggle") == 0) return 2;
    if (std::strcmp(name, "RULEUTC_IntelToggle") == 0) return 3;
    if (std::strcmp(name, "RULEUTC_ProductionToggle") == 0) return 4;
    if (std::strcmp(name, "RULEUTC_StealthToggle") == 0) return 5;
    if (std::strcmp(name, "RULEUTC_GenericToggle") == 0) return 6;
    if (std::strcmp(name, "RULEUTC_SpecialToggle") == 0) return 7;
    if (std::strcmp(name, "RULEUTC_CloakToggle") == 0) return 8;
    return -1;
}

static void fire_script_bit_callback(lua_State* L, sim::Unit* u, i32 bit, bool set) {
    if (!u || u->lua_table_ref() < 0) return;
    lua_rawgeti(L, LUA_REGISTRYINDEX, u->lua_table_ref());
    int tbl = lua_gettop(L);
    lua_pushstring(L, set ? "OnScriptBitSet" : "OnScriptBitClear");
    lua_gettable(L, tbl);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, tbl); // self
        lua_pushnumber(L, static_cast<lua_Number>(bit));
        if (lua_pcall(L, 2, 0, 0) != 0) {
            spdlog::warn("{} error: {}",
                         set ? "OnScriptBitSet" : "OnScriptBitClear",
                         lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    } else {
        lua_pop(L, 1); // non-function
    }
    lua_pop(L, 1); // tbl
}

static int unit_SetScriptBit(lua_State* L) {
    auto* u = check_unit(L);
    if (!u) return 0;

    // A name or a number. lua_type and not lua_isstring, since Lua takes either for the other.
    i32 bit = -1;
    if (lua_type(L, 2) == LUA_TNUMBER) {
        bit = static_cast<i32>(lua_tonumber(L, 2));
    } else if (lua_type(L, 2) == LUA_TSTRING) {
        bit = toggle_cap_to_bit(lua_tostring(L, 2));
    }
    if (bit < 0 || bit > 8) return 0;

    bool value = lua_toboolean(L, 3) != 0;
    bool old_value = u->get_script_bit(bit);
    u->set_script_bit(bit, value);

    // Only on a change, or the callback could call itself without end.
    if (value != old_value) {
        fire_script_bit_callback(L, u, bit, value);
    }
    return 0;
}

static int unit_GetScriptBit(lua_State* L) {
    auto* u = check_unit(L);
    if (!u) { lua_pushboolean(L, 0); return 1; }

    i32 bit = -1;
    if (lua_type(L, 2) == LUA_TNUMBER) {
        bit = static_cast<i32>(lua_tonumber(L, 2));
    } else if (lua_type(L, 2) == LUA_TSTRING) {
        bit = toggle_cap_to_bit(lua_tostring(L, 2));
    }

    lua_pushboolean(L, u->get_script_bit(bit) ? 1 : 0);
    return 1;
}

static int unit_ToggleScriptBit(lua_State* L) {
    auto* u = check_unit(L);
    if (!u) return 0;

    i32 bit = -1;
    if (lua_type(L, 2) == LUA_TNUMBER) {
        bit = static_cast<i32>(lua_tonumber(L, 2));
    } else if (lua_type(L, 2) == LUA_TSTRING) {
        bit = toggle_cap_to_bit(lua_tostring(L, 2));
    }
    if (bit < 0 || bit > 8) return 0;

    u->toggle_script_bit(bit);
    bool new_value = u->get_script_bit(bit);
    fire_script_bit_callback(L, u, bit, new_value);
    return 0;
}

static int unit_AddToggleCap(lua_State* L) {
    auto* u = check_unit(L);
    if (u && lua_type(L, 2) == LUA_TSTRING) {
        u->add_toggle_cap(lua_tostring(L, 2));
    }
    return 0;
}

static int unit_RemoveToggleCap(lua_State* L) {
    auto* u = check_unit(L);
    if (u && lua_type(L, 2) == LUA_TSTRING) {
        u->remove_toggle_cap(lua_tostring(L, 2));
    }
    return 0;
}

static int unit_TestToggleCaps(lua_State* L) {
    auto* u = check_unit(L);
    if (!u || lua_type(L, 2) != LUA_TSTRING) {
        lua_pushboolean(L, 0);
        return 1;
    }
    lua_pushboolean(L, u->has_toggle_cap(lua_tostring(L, 2)) ? 1 : 0);
    return 1;
}

/// GetResourceConsumed(self): the unit's own share of what it asks for (exe 0x006d14c8),
/// 0 before it was given anything.
static int unit_GetResourceConsumed(lua_State* L) {
    auto* u = check_unit(L);
    lua_pushnumber(L, u ? u->economy().share : 0.0f);
    return 1;
}

static int unit_SetImmobile(lua_State* L) {
    auto* u = check_unit(L);
    if (u) u->set_immobile(lua_toboolean(L, 2) != 0);
    return 0;
}

static int unit_IsMobile(lua_State* L) {
    auto* u = check_unit(L);
    bool result = false;
    if (u) result = !u->immobile() && u->max_speed() > 0;
    lua_pushboolean(L, result ? 1 : 0);
    return 1;
}

static int unit_SetUnitState(lua_State* L) {
    auto* u = check_unit(L);
    if (!u) return 0;
    const char* state = luaL_checkstring(L, 2);
    bool value = lua_toboolean(L, 3) != 0;
    u->set_unit_state(state, value);
    return 0;
}

// Intel is every entity's, since scripts give a radar or an eye to a bare one. A unit adds
// cloak and stealth.

static int entity_InitIntel(lua_State* L) {
    auto* e = check_entity(L);
    if (!e) return 0;
    // InitIntel(self, army, type, radius). The army counts for an entity that belongs to none.
    // 1-based.
    i32 army = static_cast<i32>(luaL_checknumber(L, 2)) - 1;
    const char* intel_type = luaL_checkstring(L, 3);
    // The radius may be missing and is 0 then.
    f32 radius = static_cast<f32>(luaL_optnumber(L, 4, 0));
    e->set_intel_army(army);
    e->init_intel(intel_type, radius);
    return 0;
}

static int entity_IsIntelEnabled(lua_State* L) {
    auto* e = check_entity(L);
    if (!e) { lua_pushboolean(L, 0); return 1; }
    const char* intel_type = luaL_checkstring(L, 2);
    lua_pushboolean(L, e->is_intel_enabled(intel_type) ? 1 : 0);
    return 1;
}

static int entity_GetIntelRadius(lua_State* L) {
    auto* e = check_entity(L);
    if (!e) { lua_pushnumber(L, 0); return 1; }
    const char* intel_type = luaL_checkstring(L, 2);
    lua_pushnumber(L, e->get_intel_radius(intel_type));
    return 1;
}

static int entity_SetIntelRadius(lua_State* L) {
    auto* e = check_entity(L);
    if (!e) return 0;
    const char* intel_type = luaL_checkstring(L, 2);
    f32 radius = static_cast<f32>(luaL_checknumber(L, 3));
    e->set_intel_radius(intel_type, radius);
    return 0;
}

static int entity_EnableIntel(lua_State* L) {
    auto* e = check_entity(L);
    if (!e) return 0;
    const char* intel_type = luaL_checkstring(L, 2);
    e->enable_intel(intel_type);
    return 0;
}

static int entity_DisableIntel(lua_State* L) {
    auto* e = check_entity(L);
    if (!e) return 0;
    const char* intel_type = luaL_checkstring(L, 2);
    e->disable_intel(intel_type);
    return 0;
}

// For the health bar.
int unit_GetShieldRatio(lua_State* L) {
    auto* u = check_unit(L);
    lua_pushnumber(L, u ? u->shield_ratio() : 0.0);
    return 1;
}
static int unit_SetShieldRatio(lua_State* L) {
    auto* u = check_unit(L);
    if (u) {
        f32 ratio = static_cast<f32>(luaL_checknumber(L, 2));
        u->set_shield_ratio(ratio);
    }
    return 0;
}

static int unit_SetPaused(lua_State* L) {
    if (auto* u = check_unit(L)) u->set_paused(lua_toboolean(L, 2) != 0);
    return 0;
}

static int unit_IsPaused(lua_State* L) {
    auto* u = check_unit(L);
    lua_pushboolean(L, u && u->is_paused() ? 1 : 0);
    return 1;
}

// unit:SetStunned(seconds). A new stun replaces the old one, in both directions (exe
// 0x006cd360). FAF's Unit.lua has a method of the same name that comes here.
static int unit_SetStunned(lua_State* L) {
    auto* u = check_unit(L);
    if (u) u->set_stunned_seconds(static_cast<f32>(lua_tonumber(L, 2)));
    return 0;
}

// Exe 0x006cc710.
int unit_IsStunned(lua_State* L) {
    auto* u = check_unit(L);
    lua_pushboolean(L, u && u->is_stunned() ? 1 : 0);
    return 1;
}

int unit_IsRepeatQueue(lua_State* L) {
    auto* u = check_unit(L);
    lua_pushboolean(L, u && u->repeat_build_queue() ? 1 : 0);
    return 1;
}

int unit_IsAutoMode(lua_State* L) {
    auto* u = check_unit(L);
    lua_pushboolean(L, u && u->auto_mode() ? 1 : 0);
    return 1;
}

// What its blueprint may build, less what the scripts have taken from its army or, with
// AddBuildRestriction, from itself (exe 0x006b08e0).
bool unit_can_build(lua_State* L, const sim::Unit& unit, const char* bp_id) {
    const auto cats = blueprint_categories(L, bp_id);
    if (cats.empty() || !blueprint_builds(L, unit.blueprint_id(), cats) ||
        unit.is_build_restricted(L, cats))
        return false;
    auto* sim = get_sim(L);
    const auto* brain = sim ? sim->get_army(unit.army()) : nullptr;
    return !brain || !brain->is_build_restricted(L, cats);
}

static int unit_CanBuild(lua_State* L) {
    const auto* u = check_unit(L);
    const char* target = luaL_checkstring(L, 2);
    lua_pushboolean(L, u && unit_can_build(L, *u, target) ? 1 : 0);
    return 1;
}

// unit:CanPathTo(position) -> bool, position. Asks Pathfinder::reach, for which units do not
// count, nor buildings at either end. The AI gives up without a word on a no, so the answers
// are counted for the log.
static int unit_CanPathTo(lua_State* L) {
    auto* unit = check_unit(L);
    auto* sim = get_sim(L);
    f32 dx = 0, dy = 0, dz = 0;
    if (lua_istable(L, 2)) {
        lua_rawgeti(L, 2, 1);
        dx = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        lua_rawgeti(L, 2, 2);
        dy = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        lua_rawgeti(L, 2, 3);
        dz = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
    }
    if (!unit || !sim || !sim->pathfinder()) {
        lua_pushboolean(L, 1); // fallback: allow
        push_vector3(L, {dx, dy, dz});
        return 2;
    }
    const map::Footprint body = unit->footprint();
    const auto at = body.origin(unit->position().x, unit->position().z);
    const auto to = body.origin(dx, dz);
    map::Pathfinder::Reach reach{true, to};
    if (!unit->is_air_unit())
        reach = sim->pathfinder()->reach(body, at, to, sim::Route::bounds(*sim, *unit));
    auto& c = canpath_census();
    if (reach.found) {
        c.yes++;
    } else {
        c.no++;
        const auto* grid = sim->pathfinding_grid();
        if (grid && (grid->ground_taken(at) || grid->water_taken(at))) c.no_on_obstacle++;
        spdlog::debug("[canpath] FALSE for {} layer={} from ({:.1f},{:.1f}) to ({:.1f},{:.1f})",
                      unit->blueprint_id(), unit->layer(), unit->position().x,
                      unit->position().z, dx, dz);
    }
    lua_pushboolean(L, reach.found ? 1 : 0);
    // Retail 0x006d23e0 always returns TWO values (eax=2 at 0x006d2754): the
    // answer and where the search ended, on a no as well (0x005b45e4); the
    // shipped AI sends a platoon there.
    push_vector3(L, {body.centre_x(reach.end), dy, body.centre_z(reach.end)});
    return 2;
}

static int unit_GetArmorMult(lua_State* L) {
    auto* u = check_unit(L);
    auto* sim = get_sim(L);
    if (!u || !sim) { lua_pushnumber(L, 1); return 1; }
    const char* dtype = (lua_type(L, 2) == LUA_TSTRING)
                        ? lua_tostring(L, 2) : "Normal";
    const f32 mult = u->armor_multiplier(
        dtype, sim->armor_definition().get_multiplier(u->armor_type(), dtype));
    lua_pushnumber(L, mult);
    return 1;
}

static int unit_AlterArmor(lua_State* L) {
    auto* u = check_unit(L);
    if (!u) return 0;
    const char* dtype = lua_tostring(L, 2);
    f32 mult = static_cast<f32>(lua_tonumber(L, 3));
    if (dtype) u->alter_armor(dtype, mult);
    return 0;
}

// In health a second.
static int unit_SetRegenRate(lua_State* L) {
    auto* e = check_entity(L);
    if (!e) return 0;
    e->set_regen_rate(static_cast<f32>(lua_tonumber(L, 2)));
    return 0;
}

// Back to the blueprint's Defense.RegenRate.
static int unit_RevertRegenRate(lua_State* L) {
    auto* u = check_unit(L);
    auto* sim = get_sim(L);
    if (!u || !sim) return 0;
    auto* store = sim->blueprint_store();
    if (!store) { u->set_regen_rate(0); return 0; }
    auto* entry = store->find(u->unit_id());
    if (!entry) { u->set_regen_rate(0); return 0; }

    f32 bp_regen = 0;
    store->push_lua_table(*entry, L);
    lua_pushstring(L, "Defense");
    lua_gettable(L, -2);
    if (lua_istable(L, -1)) {
        lua_pushstring(L, "RegenRate");
        lua_gettable(L, -2);
        if (lua_isnumber(L, -1))
            bp_regen = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
    }
    lua_pop(L, 2); // Defense + bp table
    u->set_regen_rate(bp_regen);
    return 0;
}

// unit:SetStat(key, value) -> whether it is new.
static int unit_SetStat(lua_State* L) {
    auto* u = check_unit(L);
    if (!u) { lua_pushboolean(L, 0); return 1; }
    if (lua_type(L, 2) != LUA_TSTRING) { lua_pushboolean(L, 0); return 1; }
    std::string key = lua_tostring(L, 2);
    f64 value = lua_isnumber(L, 3) ? lua_tonumber(L, 3) : 0;
    bool is_new = !u->has_stat(key);
    u->set_stat(key, value);
    lua_pushboolean(L, is_new ? 1 : 0);
    return 1;
}

// unit:GetStat(key, [default]) -> {Value = n}
int unit_GetStat(lua_State* L) {
    auto* u = check_unit(L);
    f64 val = 0;
    if (u && lua_type(L, 2) == LUA_TSTRING) {
        std::string key = lua_tostring(L, 2);
        f64 def = lua_isnumber(L, 3) ? lua_tonumber(L, 3) : 0;
        val = u->get_stat(key, def);
    }
    lua_newtable(L);
    lua_pushstring(L, "Value");
    lua_pushnumber(L, val);
    lua_rawset(L, -3);
    return 1;
}

static int unit_GetNukeSiloAmmoCount(lua_State* L) {
    auto* u = check_unit(L);
    lua_pushnumber(L, u ? u->nuke_silo_ammo() : 0);
    return 1;
}

static int unit_GetTacticalSiloAmmoCount(lua_State* L) {
    auto* u = check_unit(L);
    lua_pushnumber(L, u ? u->tactical_silo_ammo() : 0);
    return 1;
}

static int unit_GiveNukeSiloAmmo(lua_State* L) {
    auto* u = check_unit(L);
    if (!u) return 0;
    i32 amount = (lua_type(L, 2) == LUA_TNUMBER) ? static_cast<i32>(lua_tonumber(L, 2)) : 1;
    // FAF: with a third argument these are blocks of the missile that is being
    // built, of either kind (GiveNukeSiloAmmo.cpp, 0x006ced74).
    if (lua_gettop(L) > 2) u->set_silo_blocks(amount);
    else if (amount > 0) u->give_nuke_silo_ammo(amount);
    return 0;
}

static int unit_GiveTacticalSiloAmmo(lua_State* L) {
    auto* u = check_unit(L);
    if (!u) return 0;
    i32 amount = (lua_type(L, 2) == LUA_TNUMBER) ? static_cast<i32>(lua_tonumber(L, 2)) : 1;
    if (amount > 0) u->give_tactical_silo_ammo(amount);
    return 0;
}

static int unit_RemoveNukeSiloAmmo(lua_State* L) {
    auto* u = check_unit(L);
    if (!u) return 0;
    i32 amount = (lua_type(L, 2) == LUA_TNUMBER) ? static_cast<i32>(lua_tonumber(L, 2)) : 1;
    if (amount > 0) u->remove_nuke_silo_ammo(amount);
    return 0;
}

static int unit_RemoveTacticalSiloAmmo(lua_State* L) {
    auto* u = check_unit(L);
    if (!u) return 0;
    i32 amount = (lua_type(L, 2) == LUA_TNUMBER) ? static_cast<i32>(lua_tonumber(L, 2)) : 1;
    if (amount > 0) u->remove_tactical_silo_ammo(amount);
    return 0;
}

static int unit_StopSiloBuild(lua_State* L) {
    auto* u = check_unit(L);
    if (u) u->stop_silo_build(L);
    return 0;
}

// UserUnit:GetMissileInfo() (exe 0x008cb570). For ui_user_unit.cpp, which has raised the error
// for a unit that is gone.
int unit_GetMissileInfo(lua_State* L) {
    const auto* unit = check_unit(L);
    lua_newtable(L);
    const auto put = [&](const char* name, f64 count) {
        lua_pushstring(L, name);
        lua_pushnumber(L, count);
        lua_rawset(L, -3);
    };
    put("nukeSiloStorageCount", unit->nuke_silo_ammo());
    put("nukeSiloMaxStorageCount", unit->nuke_silo_max());
    put("tacticalSiloStorageCount", unit->tactical_silo_ammo());
    put("tacticalSiloMaxStorageCount", unit->tactical_silo_max());
    put("nukeSiloBuildCount", unit->silo_builds(true));
    put("tacticalSiloBuildCount", unit->silo_builds(false));
    return 1;
}

static int entity_SetDoNotTarget(lua_State* L) {
    auto* e = check_entity(L);
    if (!e) return 0;
    bool val = lua_toboolean(L, 2) != 0;
    e->set_do_not_target(val);
    return 0;
}

static int entity_SetReclaimable(lua_State* L) {
    auto* e = check_entity(L);
    if (!e) return 0;
    bool val = lua_toboolean(L, 2) != 0;
    e->set_reclaimable(val);
    return 0;
}

static int unit_IsValidTarget(lua_State* L) {
    auto* u = check_unit(L);
    lua_pushboolean(L, (u && !u->do_not_target()) ? 1 : 0);
    return 1;
}

static int unit_SetIsValidTarget(lua_State* L) {
    auto* u = check_unit(L);
    if (!u) return 0;
    bool val = lua_toboolean(L, 2) != 0;
    u->set_do_not_target(!val);
    return 0;
}

static int unit_SetAccMult(lua_State* L) {
    auto* u = check_unit(L);
    if (u) u->set_accel_mult(static_cast<f32>(luaL_checknumber(L, 2)));
    return 0;
}

static int unit_SetTurnMult(lua_State* L) {
    auto* u = check_unit(L);
    if (u) u->set_turn_mult(static_cast<f32>(luaL_checknumber(L, 2)));
    return 0;
}

static int unit_SetBreakOffDistanceMult(lua_State* L) {
    auto* u = check_unit(L);
    if (u) u->set_break_off_distance_mult(static_cast<f32>(luaL_checknumber(L, 2)));
    return 0;
}

static int unit_SetBreakOffTriggerMult(lua_State* L) {
    auto* u = check_unit(L);
    if (u) u->set_break_off_trigger_mult(static_cast<f32>(luaL_checknumber(L, 2)));
    return 0;
}

int unit_GetFuelRatio(lua_State* L) {
    auto* u = check_unit(L);
    lua_pushnumber(L, u ? u->fuel_ratio() : -1);
    return 1;
}

static int unit_SetFuelRatio(lua_State* L) {
    auto* u = check_unit(L);
    if (u) u->set_fuel_ratio(static_cast<f32>(luaL_checknumber(L, 2)));
    return 0;
}

static int unit_GetFuelUseTime(lua_State* L) {
    auto* u = check_unit(L);
    lua_pushnumber(L, u ? u->fuel_use_time() : 0);
    return 1;
}

static int unit_SetFuelUseTime(lua_State* L) {
    auto* u = check_unit(L);
    if (u) u->set_fuel_use_time(static_cast<f32>(luaL_checknumber(L, 2)));
    return 0;
}

static int unit_SetCreator(lua_State* L) {
    auto* u = check_unit(L);
    if (!u) return 0;
    auto* creator = check_entity(L, 2);
    u->set_creator_id(creator ? creator->entity_id() : 0);
    return 0;
}

int unit_IsInCategory(lua_State* L) {
    auto* u = check_unit(L);
    if (!u) { lua_pushboolean(L, 0); return 1; }
    // A category or just a name; scripts pass both.
    bool matches = osc::lua::unit_matches_category(L, 2, u->categories());
    lua_pushboolean(L, matches ? 1 : 0);
    return 1;
}

int unit_IsOverchargePaused(lua_State* L) {
    auto* u = check_unit(L);
    lua_pushboolean(L, (u && u->overcharge_paused()) ? 1 : 0);
    return 1;
}

static int unit_SetOverchargePaused(lua_State* L) {
    auto* u = check_unit(L);
    if (u) u->set_overcharge_paused(lua_toboolean(L, 2) != 0);
    return 0;
}

static int unit_SetFocusEntity(lua_State* L) {
    auto* u = check_unit(L);
    if (!u) return 0;
    auto* target = check_entity(L, 2);
    u->set_focus_entity_id(target ? target->entity_id() : 0);
    return 0;
}

static int unit_ClearFocusEntity(lua_State* L) {
    auto* u = check_unit(L);
    if (u) u->set_focus_entity_id(0);
    return 0;
}

static int unit_ToggleFireState(lua_State* L) {
    auto* u = check_unit(L);
    if (u) u->set_fire_state((u->fire_state() + 1) % 3);
    return 0;
}

// SetCanTakeDamage and SetCanBeKilled are methods of the scripts' Unit class, not of the
// engine.

static int unit_AddCommandCap(lua_State* L) {
    auto* u = check_unit(L);
    if (u && lua_type(L, 2) == LUA_TSTRING)
        u->add_command_cap(lua_tostring(L, 2));
    return 0;
}

static int unit_RemoveCommandCap(lua_State* L) {
    auto* u = check_unit(L);
    if (u && lua_type(L, 2) == LUA_TSTRING)
        u->remove_command_cap(lua_tostring(L, 2));
    return 0;
}

static int unit_RestoreCommandCaps(lua_State* L) {
    auto* u = check_unit(L);
    if (u) u->restore_command_caps();
    return 0;
}

static int unit_RestoreToggleCaps(lua_State* L) {
    auto* u = check_unit(L);
    if (u) u->restore_toggle_caps();
    return 0;
}

// Only this one, and only of this unit (exe 0x006cbc70). Returns the handle.
static int unit_KillManipulator(lua_State* L) {
    auto* u = check_unit(L);
    auto* m = check_manip_base_at(L, 2);
    if (u && m) {
        const auto& owned = u->manipulators();
        const bool belongs_to_unit = std::any_of(
            owned.begin(), owned.end(),
            [m](const auto& candidate) { return candidate.get() == m; });
        if (belongs_to_unit) destroy_manipulator(L, m);
    }
    lua_pushvalue(L, 2);
    return 1;
}

// Unit:TestCommandCaps(name) -> bool (exe 0x006cf4e0).
static int unit_TestCommandCaps(lua_State* L) {
    auto* unit = check_unit(L);
    const bool has = unit && lua_type(L, 2) == LUA_TSTRING &&
                     unit->has_command_cap(lua_tostring(L, 2));
    lua_pushboolean(L, has ? 1 : 0);
    return 1;
}

// The argument is a category, or a name.
static int unit_AddBuildRestriction(lua_State* L) {
    auto* u = check_unit(L);
    if (!u) return 0;
    const std::string expression = osc::lua::category_expression(L, 2);
    if (expression.empty()) {
        spdlog::warn("Unit:AddBuildRestriction on #{}: argument 2 is not a "
                     "category (got {}) — nothing restricted",
                     u->entity_id(), lua_typename(L, lua_type(L, 2)));
        return 0;
    }
    u->add_build_restriction(expression);
    return 0;
}

static int unit_RemoveBuildRestriction(lua_State* L) {
    auto* u = check_unit(L);
    if (!u) return 0;
    const std::string expression = osc::lua::category_expression(L, 2);
    if (expression.empty()) {
        spdlog::warn("Unit:RemoveBuildRestriction on #{}: argument 2 is not a "
                     "category (got {}) — nothing lifted",
                     u->entity_id(), lua_typename(L, lua_type(L, 2)));
        return 0;
    }
    u->remove_build_restriction(expression);
    return 0;
}

static int unit_RestoreBuildRestrictions(lua_State* L) {
    auto* u = check_unit(L);
    if (u) u->restore_build_restrictions();
    return 0;
}

static int unit_SetElevation(lua_State* L) {
    auto* u = check_unit(L);
    if (u) u->set_elevation_override(static_cast<f32>(luaL_checknumber(L, 2)));
    return 0;
}

static int unit_RevertElevation(lua_State* L) {
    auto* u = check_unit(L);
    if (u) u->clear_elevation_override();
    return 0;
}

static int unit_SetAutoMode(lua_State* L) {
    auto* u = check_unit(L);
    if (u) u->switch_auto_mode(lua_toboolean(L, 2) != 0, L);
    return 0;
}
const MethodEntry unit_methods[] = {
    // The rows with a contract check their number of arguments. Thirteen of retail's methods
    // are missing here.
    {"AddBuildRestriction", unit_AddBuildRestriction, unit_stack_count(2),
     "(category); adds a unit-local build restriction"},
    {"AddCommandCap", unit_AddCommandCap, unit_stack_count(2),
     "(cap name); adds the command capability"},
    {"AddToggleCap", unit_AddToggleCap, unit_stack_count(2),
     "(cap name); adds the toggle capability"},
    {"AddUnitToStorage", unit_AddUnitToStorage, unit_stack_count(2),
     "(unit); stores the unit in this transport"},
    {"CalculateWorldPositionFromRelative", unit_CalculateWorldPositionFromRelative, unit_stack_count(2),
     "(vector); full-orientation rotate then position translate"},
    {"CanBuild", unit_CanBuild, unit_stack_count(2),
     "(blueprint id); returns build eligibility boolean"},
    {"CanPathTo", unit_CanPathTo, unit_stack_count(2),
     "(position); returns boolean and accepted destination vector"},
    {"ClearFocusEntity", unit_ClearFocusEntity, unit_stack_count(1),
     "(); clears the focus entity and returns nothing"},
    {"GetArmorMult", unit_GetArmorMult, unit_stack_count(2),
     "(damage type); returns the armor multiplier"},
    {"GetBlip", unit_GetBlip, unit_stack_count(2),
     "(army index); returns that army's blip or nil"},
    {"GetBuildRate", unit_GetBuildRate, unit_stack_count(1),
     "(); returns build rate in fraction per second"},
    {"GetCargo", unit_GetCargo, unit_stack_count(1),
     "(); returns an array of transported units"},
    {"GetCommandQueue", unit_GetCommandQueue, unit_stack_count(1),
     "(); returns the ordered command queue table"},
    {"GetConsumptionPerSecondEnergy", unit_GetConsumptionPerSecondEnergy, unit_stack_count(1),
     "(); returns energy consumption per second"},
    {"GetConsumptionPerSecondMass", unit_GetConsumptionPerSecondMass, unit_stack_count(1),
     "(); returns mass consumption per second"},
    {"GetCurrentLayer", unit_GetCurrentLayer, unit_stack_count(1),
     "(); returns the current movement-layer name"},
    {"GetFireState", unit_GetFireState, unit_stack_count(1),
     "(); returns the integer retaliation fire state"},
    {"GetFocusUnit", unit_GetFocusUnit, unit_stack_count(1),
     "(); returns the focused unit or nil"},
    {"GetFuelRatio", unit_GetFuelRatio, unit_stack_count(1),
     "(); returns remaining fuel ratio in [0,1]"},
    {"GetFuelUseTime", unit_GetFuelUseTime, unit_stack_count(1),
     "(); returns remaining fuel time in seconds"},
    {"GetGuardedUnit", unit_GetGuardedUnit, unit_stack_count(1),
     "(); returns the guarded unit or nil"},
    {"GetGuards", unit_GetGuards, unit_stack_count(1),
     "(); returns guards in stable entity-id order"},
    {"GetHealth", entity_GetHealth, unit_stack_count(1),
     "(); returns current health as a number"},
    {"GetNavigator", unit_GetNavigator, unit_stack_count(1),
     "(); returns this unit's navigator handle"},
    {"GetNukeSiloAmmoCount", unit_GetNukeSiloAmmoCount, unit_stack_count(1),
     "(); returns nuclear silo ammunition count"},
    {"GetNumBuildOrders", unit_GetNumBuildOrders, unit_stack_count(2),
     "(category); sums matching retail command counts"},
    {"GetProductionPerSecondMass", unit_GetProductionPerSecondMass, unit_stack_count(1),
     "(); returns mass production per second"},
    {"GetRallyPoint", unit_GetRallyPoint, unit_stack_count(1),
     "(); returns the factory rally-point vector"},
    {"GetResourceConsumed", unit_GetResourceConsumed, unit_stack_count(1),
     "(); returns last-tick requested-resource fraction"},
    {"GetShieldRatio", unit_GetShieldRatio, unit_stack_count(1),
     "(); returns current shield ratio in [0,1]"},
    {"GetStat", unit_GetStat, unit_stack_count(2) | unit_stack_count(3),
     "(name[,default]); returns a table with Value"},
    {"GetTacticalSiloAmmoCount", unit_GetTacticalSiloAmmoCount, unit_stack_count(1),
     "(); returns tactical silo ammunition count"},
    {"GetTargetEntity", unit_GetTargetEntity, unit_stack_count(1),
     "(); returns the target entity or nil"},
    {"GetUnitId", unit_GetUnitId, unit_stack_count(1),
     "(); returns the unit blueprint identifier"},
    {"GetVelocity", unit_GetVelocity, unit_stack_count(1),
     "(); returns x,y,z velocity in ogrids per tick"},
    {"GetWeapon", unit_GetWeapon, unit_stack_count(2),
     "(one-based index); returns the indexed weapon"},
    {"GetWeaponCount", unit_GetWeaponCount, unit_stack_count(1),
     "(); returns count excluding dummy weapons"},
    {"GetWorkProgress", unit_GetWorkProgress, unit_stack_count(1),
     "(); returns work progress fraction"},
    {"GiveNukeSiloAmmo", unit_GiveNukeSiloAmmo, unit_stack_count(2) | unit_stack_count(3),
     "(amount [, blocks]); adds nuclear silo ammunition, or in FAF blocks of a missile"},
    {"GiveTacticalSiloAmmo", unit_GiveTacticalSiloAmmo, unit_stack_count(2),
     "(amount); adds tactical silo ammunition"},
    {"HideBone", unit_HideBone, unit_stack_count(3),
     "(bone,recurse); hides bone and optional subtree"},
    {"IsBeingBuilt", unit_IsBeingBuilt, unit_stack_count(1),
     "(); returns whether construction is incomplete"},
    {"IsCapturable", unit_IsCapturable, unit_stack_count(1),
     "(); returns whether the unit can be captured"},
    {"IsIdleState", unit_IsIdleState, unit_stack_count(1),
     "(); returns whether the unit is idle"},
    {"IsMobile", unit_IsMobile, unit_stack_count(1),
     "(); returns blueprint mobility classification"},
    {"IsMoving", unit_IsMoving, unit_stack_count(1),
     "(); returns tick-to-tick movement state"},
    {"IsOverchargePaused", unit_IsOverchargePaused, unit_stack_count(1),
     "(); returns overcharge paused state"},
    {"IsPaused", unit_IsPaused, unit_stack_count(1),
     "(); returns task pause state"},
    {"IsUnitState", unit_IsUnitState, unit_stack_count(2),
     "(state name); returns current unit-state membership"},
    {"RemoveBuildRestriction", unit_RemoveBuildRestriction, unit_stack_count(2),
     "(category); removes a unit-local build restriction"},
    {"RemoveCommandCap", unit_RemoveCommandCap, unit_stack_count(2),
     "(cap name); removes the command capability"},
    {"RemoveNukeSiloAmmo", unit_RemoveNukeSiloAmmo, unit_stack_count(2),
     "(amount); removes nuclear silo ammunition"},
    {"RemoveTacticalSiloAmmo", unit_RemoveTacticalSiloAmmo, unit_stack_count(2),
     "(amount); removes tactical silo ammunition"},
    {"RemoveToggleCap", unit_RemoveToggleCap, unit_stack_count(2),
     "(cap name); removes the toggle capability"},
    {"RestoreBuildRestrictions", unit_RestoreBuildRestrictions, unit_stack_count(1),
     "(); restores blueprint build restrictions"},
    {"RevertCollisionShape", entity_RevertCollisionShape, unit_stack_count(1),
     "(); restores the blueprint collision shape"},
    {"RevertElevation", unit_RevertElevation, unit_stack_count(1),
     "(); restores blueprint elevation"},
    {"RevertRegenRate", unit_RevertRegenRate, unit_stack_count(1),
     "(); restores blueprint health regeneration rate"},
    {"SetAccMult", unit_SetAccMult, unit_stack_count(2),
     "(multiplier); sets acceleration multiplier"},
    {"SetAutoMode", unit_SetAutoMode, unit_stack_count(2),
     "(boolean); sets automatic silo/assist mode"},
    {"SetBlockCommandQueue", unit_SetBlockCommandQueue, unit_stack_count(2),
     "(boolean); sets command-queue blocking"},
    {"SetBreakOffDistanceMult", unit_SetBreakOffDistanceMult, unit_stack_count(2),
     "(multiplier); sets break-off distance multiplier"},
    {"SetBreakOffTriggerMult", unit_SetBreakOffTriggerMult, unit_stack_count(2),
     "(multiplier); sets break-off trigger multiplier"},
    {"SetBuildRate", unit_SetBuildRate, unit_stack_count(2),
     "(rate); sets build fraction per second"},
    {"SetBusy", unit_SetBusy, unit_stack_count(2),
     "(boolean); sets busy state"},
    {"SetCapturable", unit_SetCapturable, unit_stack_count(2),
     "(boolean); sets capturable state"},
    {"SetConsumptionActive", unit_SetConsumptionActive, unit_stack_count(2),
     "(boolean); enables resource consumption"},
    {"SetConsumptionPerSecondEnergy", unit_SetConsumptionPerSecondEnergy, unit_stack_count(2),
     "(amount); sets energy consumption per second"},
    {"SetConsumptionPerSecondMass", unit_SetConsumptionPerSecondMass, unit_stack_count(2),
     "(amount); sets mass consumption per second"},
    {"SetCreator", unit_SetCreator, unit_stack_count(2),
     "(unit or nil); sets or clears creator"},
    {"SetStrategicUnderlay", unit_SetStrategicUnderlay, unit_stack_count(2),
     "0x6cc280: unit, name of the icon"},
    {"SetCustomName", entity_SetCustomName, unit_stack_count(2),
     "(string); sets the displayed custom unit name"},
    {"SetDoNotTarget", entity_SetDoNotTarget, unit_stack_count(2),
     "(boolean); sets enemy target-acquisition veto"},
    {"SetElevation", unit_SetElevation, unit_stack_count(2),
     "(ogrids); sets unit elevation override"},
    {"SetFireState", unit_SetFireState, unit_stack_count(2),
     "(integer); sets retaliation fire state"},
    {"SetFocusEntity", unit_SetFocusEntity, unit_stack_count(2),
     "(entity or nil); sets or clears focus entity"},
    {"SetFuelRatio", unit_SetFuelRatio, unit_stack_count(2),
     "(ratio); sets remaining fuel ratio"},
    {"SetFuelUseTime", unit_SetFuelUseTime, unit_stack_count(2),
     "(seconds); sets remaining fuel time"},
    {"SetImmobile", unit_SetImmobile, unit_stack_count(2),
     "(boolean); sets locomotion immobility"},
    {"SetOverchargePaused", unit_SetOverchargePaused, unit_stack_count(2),
     "(boolean); sets overcharge paused state"},
    {"SetPaused", unit_SetPaused, unit_stack_count(2),
     "(boolean); sets task pause state"},
    {"SetProductionActive", unit_SetProductionActive, unit_stack_count(2),
     "(boolean); enables resource production"},
    {"SetProductionPerSecondEnergy", unit_SetProductionPerSecondEnergy, unit_stack_count(2),
     "(amount); sets energy production per second"},
    {"SetProductionPerSecondMass", unit_SetProductionPerSecondMass, unit_stack_count(2),
     "(amount); sets mass production per second"},
    {"SetReclaimable", entity_SetReclaimable, unit_stack_count(2),
     "(boolean); sets reclaimable state"},
    {"SetRegenRate", unit_SetRegenRate, unit_stack_count(2),
     "(health per second); sets regeneration rate"},
    {"SetScriptBit", unit_SetScriptBit, unit_stack_count(3),
     "(bit,state); sets script bit and dispatches change"},
    {"SetShieldRatio", unit_SetShieldRatio, unit_stack_count(2),
     "(ratio); sets current shield ratio"},
    {"SetSpeedMult", unit_SetSpeedMult, unit_stack_count(2),
     "(multiplier); sets movement-speed multiplier"},
    {"SetStat", unit_SetStat, unit_stack_count(3),
     "(name,value); writes statistic and returns new-key boolean"},
    {"SetStunned", unit_SetStunned, unit_stack_count(2),
     "(seconds); sets stun duration at ten ticks per second"},
    {"SetTurnMult", unit_SetTurnMult, unit_stack_count(2),
     "(multiplier); sets turn-rate multiplier"},
    {"SetUnSelectable", entity_SetUnSelectable, unit_stack_count(2),
     "(boolean); sets selection veto"},
    {"SetUnitState", unit_SetUnitState, unit_stack_count(3),
     "(state name,boolean); sets named unit state"},
    {"SetWorkProgress", unit_SetWorkProgress, unit_stack_count(2),
     "(fraction); sets work progress"},
    {"ShowBone", unit_ShowBone, unit_stack_count(3),
     "(bone,recurse); shows bone and optional subtree"},
    {"StopSiloBuild", unit_StopSiloBuild, unit_stack_count(1),
     "(); stops the active missile build"},
    {"TestCommandCaps", unit_TestCommandCaps, unit_stack_count(2),
     "(cap name); tests current command capability"},
    {"TestToggleCaps", unit_TestToggleCaps, unit_stack_count(2),
     "(cap name); tests current toggle capability"},
    {"TransportDetachAllUnits", unit_TransportDetachAllUnits, unit_stack_count(2),
     "(destroy flag); detaches all transported units"},
    {"TransportHasAvailableStorage", unit_TransportHasAvailableStorage, unit_stack_count(1),
     "(); returns whether any transport storage remains"},
    {"TransportHasSpaceFor", unit_TransportHasSpaceFor, unit_stack_count(2),
     "(unit); returns whether target fits in transport"},

    // Contracts that no shipped script needs.
    {"AlterArmor", unit_AlterArmor, unit_stack_count(3),
     "(damage type,multiplier); overrides armor on this unit only"},
    {"GetProductionPerSecondEnergy", unit_GetProductionPerSecondEnergy,
     unit_stack_count(1), "(); returns energy production per second"},
    {"GetScriptBit", unit_GetScriptBit, unit_stack_count(2),
     "(toggle cap); returns that script-bit state"},
    {"IsStunned", unit_IsStunned, unit_stack_count(1),
     "(); returns whether the remaining stun ticks are nonzero"},
    {"IsValidTarget", unit_IsValidTarget, unit_stack_count(1),
     "(); returns the inverse of the do-not-target flag"},
    {"KillManipulator", unit_KillManipulator, unit_stack_count(2),
     "(manipulator); destroys that owned handle and returns it"},
    {"RestoreCommandCaps", unit_RestoreCommandCaps, unit_stack_count(1),
     "(); restores the blueprint command-capability mask"},
    {"RestoreToggleCaps", unit_RestoreToggleCaps, unit_stack_count(1),
     "(); restores the blueprint toggle-capability mask"},
    {"SetIsValidTarget", unit_SetIsValidTarget, unit_stack_count(2),
     "(boolean); stores the inverse do-not-target flag"},
    {"ToggleFireState", unit_ToggleFireState, unit_stack_count(1),
     "(); advances fire state modulo three"},
    {"ToggleScriptBit", unit_ToggleScriptBit, unit_stack_count(2),
     "(toggle cap); flips that script bit and dispatches its callback"},

    // FAF's, and what the original has on every entity.
    {"ForceAltFootprint",           unit_ForceAltFootprint}, // FAF's EntityGetFootprint.cpp
    {"GetBoneDirection",            entity_GetBoneDirection},
    {"IsValidBone",                 entity_IsValidBone},
    {"SetAmbientSound",              entity_SetAmbientSound},
    {"SetCollisionShape",           entity_SetCollisionShape},
    {"SetMesh",                     entity_SetMesh},
    {nullptr, nullptr},
};

static int nav_SetSpeedThroughGoal(lua_State* L) {
    auto* nav = check_navigator(L);
    if (nav) nav->set_speed_through_goal(lua_toboolean(L, 2) != 0);
    return 0;
}

/// navigator:SetDestUnit(unit): to where that unit is now (exe 0x005aac50). The way
/// does not follow it: whoever wants that asks again, as FAF's fire beetle does.
static int nav_SetDestUnit(lua_State* L) {
    auto* nav = check_navigator(L);
    const auto* target = check_entity(L, 2);
    if (nav && target && !target->destroyed()) nav->set_goal(target->position());
    return 0;
}

// navigator
const MethodEntry navigator_methods[] = {
    {"SetDestUnit",             nav_SetDestUnit},
    {"SetSpeedThroughGoal",     nav_SetSpeedThroughGoal},
    {"SetGoal",                 nav_SetGoal},
    {"AbortMove",               nav_AbortMove},
    {"GetCurrentTargetPos",     nav_GetCurrentTargetPos},
    {nullptr, nullptr},
};

// CollisionManipulator: WatchBone(boneName)
static int coldet_WatchBone(lua_State* L) {
    auto* m = check_manip_base(L);
    if (!m || !m->owner()) return 0;
    auto* cd = static_cast<sim::CollisionDetectorManipulator*>(m);
    i32 bone_idx = resolve_bone_index(m->owner(), L, 2);
    cd->watch_bone(bone_idx);
    // Returns self, so that calls can be chained.
    lua_pushvalue(L, 1);
    return 1;
}

// CollisionManipulator:EnableTerrainCheck(bool) chooses the test and does not switch it on
// (Moho 0x102213f9): with it the bone is held against the ground, without it it is about
// footfalls.
static int coldet_EnableTerrainCheck(lua_State* L) {
    auto* m = check_manip_base(L);
    if (!m) return 0;
    auto* cd = static_cast<sim::CollisionDetectorManipulator*>(m);
    // A missing argument is false.
    cd->set_terrain_check(lua_toboolean(L, 2) != 0);
    lua_pushvalue(L, 1);  // self, for chaining, as WatchBone does
    return 1;
}

void call_on_teleport_unit(lua_State* L, sim::Unit& unit, float x, float z) {
    if (!L || unit.lua_table_ref() < 0) return;
    const int top = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, unit.lua_table_ref());
    lua_pushstring(L, "OnTeleportUnit");
    lua_gettable(L, -2);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, top + 1); // self
        lua_pushvalue(L, top + 1); // teleporter
        push_vector3(L, {x, 0, z});
        const auto& q = unit.orientation();
        push_quaternion(L, q.x, q.y, q.z, q.w);
        if (lua_pcall(L, 4, 0, 0) != 0)
            spdlog::warn("OnTeleportUnit error: {}", lua_tostring(L, -1));
    }
    lua_settop(L, top);
}

const MethodEntry collision_manipulator_methods[] = {
    {"WatchBone",               coldet_WatchBone},
    {"EnableTerrainCheck",      coldet_EnableTerrainCheck},
    {nullptr, nullptr},
};

// For classes without methods of their own.
const MethodEntry empty_methods[] = {
    {nullptr, nullptr},
};

const MethodEntry entity_category_methods[] = {
    {nullptr, nullptr},
};

} // namespace osc::lua
