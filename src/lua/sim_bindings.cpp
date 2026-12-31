#include "lua/sim_bindings.hpp"
#include "lua/mp_net_state.hpp"
#include "lua/moho_bindings.hpp"
#include "vfs/virtual_file_system.hpp"
#include "lua/category_utils.hpp"
#include "lua/enum_word.hpp"
#include "lua/quaternion_lua.hpp"
#include "lua/lua_handles.hpp"
#include "lua/script_task.hpp"
#include "lua/lua_state.hpp"
#include "lua/sync_channel.hpp"
#include "core/app_clock.hpp"
#include "core/game_profile.hpp"
#include "core/same_word.hpp"
#include "map/pathfinder.hpp"
#include "map/terrain.hpp"
#include "sim/army_brain.hpp"
#include "sim/blueprint_bool.hpp"
#include "sim/blueprint_shape.hpp"
#include "sim/aa_stats.hpp"
#include "sim/combat_tally.hpp"
#include "sim/intel_probe.hpp"
#include "sim/bone_cache.hpp"
#include "sim/bone_data.hpp"
#include "sim/entity.hpp"
#include "sim/economy_event.hpp"
#include "sim/ieffect.hpp"
#include "sim/manipulator.hpp"
#include "sim/sim_state.hpp"
#include "sim/prop.hpp"
#include "sim/prop_ledger.hpp"
#include "sim/projectile.hpp"
#include "sim/platoon.hpp"
#include "sim/shield.hpp"
#include "sim/starting_layer.hpp"
#include "sim/terrain_types.hpp"
#include "sim/waitable.hpp"
#include <set>
#include "sim/unit.hpp"
#include "sim/unit_command.hpp"
#include "sim/weapon.hpp"
#include "blueprints/blueprint_store.hpp"
#include "core/maths.h"
// For DebugGetSelection.
#include "ui/input_handler.hpp"
#include "renderer/renderer.hpp"
#include "renderer/emitter_blueprint.hpp"  // emitter Lifetime (shared with the renderer)
#include "lua/lua_shape.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <spdlog/spdlog.h>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

#include "lua/lua_stubs.hpp"
#include "lua/retail_unit_set.hpp"
#include "lua/string_bindings.hpp"

namespace osc::lua {

// Where units got their script class from, for the log.
UnitScriptCensus g_unit_census;
UnitScriptCensus unit_script_census() { return g_unit_census; }

/// Defined beside create_prop, which calls it too.
static void apply_blueprint_collision(lua_State* L, sim::Entity& e,
                                      blueprints::BlueprintStore* store,
                                      const std::string& bp_id);

// In ui_globals_orders.cpp. For DebugGetSelection.
ui::InputHandler* get_input_handler(lua_State* L);

// In ui_globals_session.cpp. Localization.lua is loaded in both states.
int l_AudioSetLanguage(lua_State* L);
int l_HasLocalizedVO(lua_State* L);

static sim::SimState* get_sim(lua_State* L) {
    lua_pushstring(L, "osc_sim_state");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* sim = static_cast<sim::SimState*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return sim;
}

/// A number from 1, or a name. Returns the index from 0, or -1.
static i32 resolve_army(lua_State* L, int arg, sim::SimState* sim) {
    if (lua_isnumber(L, arg)) {
        return static_cast<i32>(lua_tonumber(L, arg)) - 1;
    }
    if (lua_isstring(L, arg) && sim) {
        const char* name = lua_tostring(L, arg);
        auto* brain = sim->get_army_by_name(name);
        if (brain) return brain->index();
    }
    return -1;
}

/// The army of an entity that a script makes: its Owner's, who is an entity or the number of
/// an army counted from 0. Without an Owner it is Army, counted from 1, and without either it
/// has none, nor has one whose Owner is gone (exe 0x00698e38 to 0x00698f52, FAF 0x00692330).
static i32 army_of_spec(lua_State* L, int spec, const sim::SimState& sim) {
    if (lua_type(L, spec) != LUA_TTABLE) return -1;
    lua_pushstring(L, "Owner");
    lua_gettable(L, spec);
    lua_pushstring(L, "Army");
    lua_gettable(L, spec);
    const int army_at = lua_gettop(L), owner_at = army_at - 1;
    i32 army = -1;
    if (lua_type(L, owner_at) == LUA_TNUMBER) {
        army = static_cast<i32>(lua_tonumber(L, owner_at));
    } else if (!lua_isnil(L, owner_at)) {
        if (const auto* owner = check_entity(L, owner_at))
            army = owner->army();
        else if (!lua_istable(L, owner_at) || handle_entity_id(L, owner_at) == 0)
            luaL_error(L, "the owner is no object of the game");
    } else if (!lua_isnil(L, army_at)) {
        army = static_cast<i32>(luaL_checknumber(L, army_at)) - 1;
        if (army < 0) luaL_error(L, "armies are counted from 1");
    }
    lua_settop(L, owner_at - 1);
    return army >= 0 && army < static_cast<i32>(sim.army_count()) ? army : -1;
}

/// _c_CreateEntity(self, spec)
static int l_c_CreateEntity(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) return luaL_error(L, "_c_CreateEntity: no SimState");

    // Checked before the entity is made, since writing into something that is no table would
    // crash.
    luaL_checktype(L, 1, LUA_TTABLE);

    const i32 army = army_of_spec(L, 2, *sim);
    auto entity = std::make_unique<sim::Entity>();
    entity->set_army(army);
    u32 id = sim->entity_registry().register_entity(std::move(entity));
    auto* ent = sim->entity_registry().find(id);

    // OSC_PROJ_TRACE=1 names the script that asked for this entity.
    static const bool trace = std::getenv("OSC_PROJ_TRACE") != nullptr;
    if (trace) {
        std::string tb;
        lua_Debug ar;
        for (int level = 1; level < 8 && lua_getstack(L, level, &ar); ++level) {
            if (lua_getinfo(L, "Sln", &ar) == 0) continue;
            tb += fmt::format(" <- {}:{}({})", ar.source ? ar.source : "?",
                              ar.currentline, ar.name ? ar.name : "?");
        }
        spdlog::info("ENTTRACE created entity #{}{}", id, tb);
    }

    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, ent);
    lua_rawset(L, 1);

    lua_pushstring(L, "_entity_id");
    lua_pushnumber(L, id);
    lua_rawset(L, 1);

    lua_pushvalue(L, 1);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    ent->set_lua_table_ref(ref);

    return 0;
}

// -- Making a unit --
// Makes the unit and its table, which stays on the stack, and returns the entity id, or 0. No
// script is called; that is the caller's business. With `being_built` it has 1 health and
// nothing of it is built. `requested_layer` is an ELayer bit or 0.
static void claim_ground_of(lua_State* L, sim::SimState& sim, const sim::Unit& unit);

/// brain:<event>(), when its script has one.
static void call_brain(lua_State* L, const sim::ArmyBrain& brain, const char* event) {
    if (brain.lua_table_ref() < 0) return;
    lua_rawgeti(L, LUA_REGISTRYINDEX, brain.lua_table_ref());
    const int tbl = lua_gettop(L);
    lua_pushstring(L, event);
    lua_gettable(L, tbl);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, tbl);
        if (lua_pcall(L, 1, 0, 0) != 0)
            spdlog::warn("{} error: {}", event, lua_tostring(L, -1));
    }
    lua_settop(L, tbl - 1);
}

/// 1 if the blueprint does not say.
static f32 cap_cost_of(lua_State* L, const sim::SimState& sim, const std::string& blueprint) {
    auto* store = sim.blueprint_store();
    auto* entry = store ? store->find(blueprint) : nullptr;
    if (!entry) return 1.0f;
    const int top = lua_gettop(L);
    f32 cost = 1.0f;
    store->push_lua_table(*entry, L);
    lua_pushstring(L, "General");
    lua_gettable(L, -2);
    if (lua_istable(L, -1)) {
        lua_pushstring(L, "CapCost");
        lua_gettable(L, -2);
        if (lua_isnumber(L, -1)) cost = static_cast<f32>(lua_tonumber(L, -1));
    }
    lua_settop(L, top);
    return cost;
}

bool room_for_unit(lua_State* L, int army, const std::string& blueprint, bool tell) {
    auto* sim = get_sim(L);
    auto* brain = sim ? sim->get_army(army) : nullptr;
    if (!brain) return true;
    if (brain->has_room_for(cap_cost_of(L, *sim, blueprint), sim->entity_registry())) return true;
    spdlog::debug("unit cap: army {} has no room for {}", army, blueprint);
    if (tell) call_brain(L, *brain, "OnUnitCapLimitReached");
    return false;
}

static u32 create_unit_core(lua_State* L, const char* bp_id, int army,
                             f32 x, f32 y, f32 z, bool being_built,
                             u8 requested_layer = 0) {
    auto* sim = get_sim(L);
    if (!sim) return 0;

    auto* store = sim->blueprint_store();

    // GetUnitId gives the blueprint's name (exe 0x006ca63f), however the script that
    // made the unit wrote it: FAF's satellite is a CreateUnitHPR('XEA0002').
    const auto* known = store ? store->find(bp_id) : nullptr;
    const std::string name = known ? known->id : bp_id;
    auto unit = std::make_unique<sim::Unit>();
    unit->set_blueprint_id(name);
    unit->set_unit_id(name);
    unit->set_army(army);
    unit->set_position({x, y, z});
    sim::LayerFootprint layer_footprint;
    u8 walked_caps = 0; // Footprint.OccupancyCaps: a mobile unit's, from footprints.lua
    bool immobile = false;
    f32 elevation = 0; // Physics.Elevation

    if (being_built) {
        unit->set_fraction_complete(0.0f);
        unit->set_is_being_built(true);
        unit->worked_on(sim->tick_count());
    } else {
        unit->set_fraction_complete(1.0f);
    }

    if (store) {
        auto* entry = store->find(bp_id);
        if (entry) {
            // At the top, else in Defense.
            auto hp = store->get_number_field(*entry, "MaxHealth", L);
            if (!hp) {
                store->push_lua_table(*entry, L);
                lua_pushstring(L, "Defense");
                lua_gettable(L, -2);
                if (lua_istable(L, -1)) {
                    lua_pushstring(L, "MaxHealth");
                    lua_gettable(L, -2);
                    if (lua_isnumber(L, -1)) hp = lua_tonumber(L, -1);
                    lua_pop(L, 1);
                }
                lua_pop(L, 2);
            }
            if (hp) {
                unit->set_max_health(static_cast<f32>(*hp));
                unit->set_health(being_built ? 1.0f : static_cast<f32>(*hp));
            }

            // From Physics.
            store->push_lua_table(*entry, L);
            lua_pushstring(L, "Physics");
            lua_gettable(L, -2);
            if (lua_istable(L, -1)) {
                auto read_physics = [&](const char* field, auto setter) {
                    lua_pushstring(L, field);
                    lua_rawget(L, -2);
                    if (lua_isnumber(L, -1))
                        (unit.get()->*setter)(
                            static_cast<f32>(lua_tonumber(L, -1)));
                    lua_pop(L, 1);
                };
                read_physics("MaxSpeed", &sim::Unit::set_max_speed);
                read_physics("MaxSpeedReverse", &sim::Unit::set_reverse_speed);
                read_physics("BackUpDistance", &sim::Unit::set_backup_distance);
                read_physics("MaxAcceleration",
                             &sim::Unit::set_max_acceleration);
                read_physics("MaxBrake", &sim::Unit::set_max_brake);
                read_physics("MaxSteerForce", &sim::Unit::set_max_steer_force);
                read_physics("TurnRadius", &sim::Unit::set_turn_radius);
                read_physics("RotateOnSpotThreshold", &sim::Unit::set_rotate_on_spot_threshold);
                lua_pushstring(L, "RotateOnSpot");
                lua_rawget(L, -2);
                if (!lua_isnil(L, -1))
                    unit->set_rotate_on_spot(sim::blueprint_bool(L, -1, false));
                lua_pop(L, 1);
                read_physics("LayerTransitionDuration",
                             &sim::Unit::set_layer_transition_duration);
                read_physics("LayerChangeOffsetHeight",
                             &sim::Unit::set_layer_change_offset_height);
            }
            lua_pop(L, 2);

            store->push_lua_table(*entry, L);
            lua_pushstring(L, "Weapon");
            lua_gettable(L, -2);
            if (lua_istable(L, -1)) {
                int wep_table = lua_gettop(L);
                for (int wi = 1; ; wi++) {
                    lua_rawgeti(L, wep_table, wi);
                    if (lua_isnil(L, -1)) { lua_pop(L, 1); break; }
                    if (!lua_istable(L, -1)) { lua_pop(L, 1); continue; }
                    int we = lua_gettop(L);

                    // A DummyWeapon is a note to the scripts. The engine makes no weapon of it
                    // (exe 0x006aca46), and the next entry takes its number.
                    lua_pushstring(L, "DummyWeapon");
                    lua_gettable(L, we);
                    const bool dummy = sim::blueprint_bool(L, -1, false);
                    lua_pop(L, 1);
                    if (dummy) { lua_pop(L, 1); continue; }

                    auto weapon = std::make_unique<sim::Weapon>();
                    weapon->weapon_index = unit->weapon_count();
                    weapon->water_level = sim->water_level();

                    lua_pushstring(L, "Label");
                    lua_gettable(L, we);
                    if (lua_isstring(L, -1)) weapon->label = lua_tostring(L, -1);
                    lua_pop(L, 1);

                    lua_pushstring(L, "MaxRadius");
                    lua_gettable(L, we);
                    if (lua_isnumber(L, -1)) weapon->max_range = static_cast<f32>(lua_tonumber(L, -1));
                    lua_pop(L, 1);

                    lua_pushstring(L, "MinRadius");
                    lua_gettable(L, we);
                    if (lua_isnumber(L, -1)) weapon->min_range = static_cast<f32>(lua_tonumber(L, -1));
                    lua_pop(L, 1);

                    lua_pushstring(L, "MaxHeightDiff");
                    lua_gettable(L, we);
                    if (lua_isnumber(L, -1)) weapon->max_height_diff = static_cast<f32>(lua_tonumber(L, -1));
                    lua_pop(L, 1);

                    // Without a length the beam reaches MaxRadius, without a delay it strikes
                    // every tick.
                    lua_pushstring(L, "MaximumBeamLength");
                    lua_gettable(L, we);
                    if (lua_isnumber(L, -1))
                        weapon->maximum_beam_length = static_cast<f32>(lua_tonumber(L, -1));
                    lua_pop(L, 1);

                    lua_pushstring(L, "BeamCollisionDelay");
                    lua_gettable(L, we);
                    if (lua_isnumber(L, -1))
                        weapon->beam_collision_delay = static_cast<f32>(lua_tonumber(L, -1));
                    lua_pop(L, 1);

                    lua_pushstring(L, "RateOfFire");
                    lua_gettable(L, we);
                    if (lua_isnumber(L, -1)) weapon->rate_of_fire = static_cast<f32>(lua_tonumber(L, -1));
                    lua_pop(L, 1);

                    lua_pushstring(L, "Damage");
                    lua_gettable(L, we);
                    if (lua_isnumber(L, -1)) weapon->damage = static_cast<f32>(lua_tonumber(L, -1));
                    lua_pop(L, 1);

                    lua_pushstring(L, "DamageRadius");
                    lua_gettable(L, we);
                    if (lua_isnumber(L, -1)) weapon->damage_radius = static_cast<f32>(lua_tonumber(L, -1));
                    lua_pop(L, 1);

                    lua_pushstring(L, "DamageType");
                    lua_gettable(L, we);
                    if (lua_isstring(L, -1)) weapon->damage_type = lua_tostring(L, -1);
                    lua_pop(L, 1);

                    lua_pushstring(L, "MuzzleVelocity");
                    lua_gettable(L, we);
                    if (lua_isnumber(L, -1)) weapon->muzzle_velocity = static_cast<f32>(lua_tonumber(L, -1));
                    lua_pop(L, 1);

                    // For targets nearer than this the shot is slower, by sqrt(distance /
                    // this), or it would fly over them.
                    lua_pushstring(L, "MuzzleVelocityReduceDistance");
                    lua_gettable(L, we);
                    if (lua_isnumber(L, -1))
                        weapon->muzzle_velocity_reduce_distance =
                            static_cast<f32>(lua_tonumber(L, -1));
                    lua_pop(L, 1);

                    lua_pushstring(L, "MuzzleVelocityRandom");
                    lua_gettable(L, we);
                    if (lua_isnumber(L, -1))
                        weapon->muzzle_velocity_random =
                            static_cast<f32>(lua_tonumber(L, -1));
                    lua_pop(L, 1);

                    lua_pushstring(L, "TargetCheckInterval");
                    lua_gettable(L, we);
                    if (lua_isnumber(L, -1))
                        weapon->target_check_interval =
                            static_cast<f32>(lua_tonumber(L, -1));
                    lua_pop(L, 1);

                    lua_pushstring(L, "ReTargetOnMiss");
                    lua_gettable(L, we);
                    weapon->retarget_on_miss = sim::blueprint_bool(L, -1, false);
                    lua_pop(L, 1);
                    lua_pushstring(L, "AimsStraightOnDisable");
                    lua_gettable(L, we);
                    weapon->aims_straight_on_disable = sim::blueprint_bool(L, -1, false);
                    lua_pop(L, 1);

                    lua_pushstring(L, "AlwaysRecheckTarget");
                    lua_gettable(L, we);
                    weapon->always_recheck_target =
                        sim::blueprint_bool(L, -1, weapon->always_recheck_target);
                    lua_pop(L, 1);

                    for (auto [key, field] :
                         {std::pair<const char*, bool*>{
                              "AutoInitiateAttackCommand",
                              &weapon->auto_initiate_attack},
                          {"PrefersPrimaryWeaponTarget",
                           &weapon->prefers_primary_target},
                          {"StopOnPrimaryWeaponBusy",
                           &weapon->stop_on_primary_busy},
                          {"NeedPrep", &weapon->need_prep},
                          {"SlavedToBody", &weapon->slaved_to_body}}) {
                        lua_pushstring(L, key);
                        lua_gettable(L, we);
                        *field = sim::blueprint_bool(L, -1, *field);
                        lua_pop(L, 1);
                    }

                    lua_pushstring(L, "SlavedToBodyArcRange");
                    lua_gettable(L, we);
                    if (lua_isnumber(L, -1))
                        weapon->slaved_to_body_arc =
                            static_cast<f32>(lua_tonumber(L, -1));
                    lua_pop(L, 1);

                    // A MULTIPLIER of MaxRadius, not a distance (exe 0x005debe2).
                    lua_pushstring(L, "TrackingRadius");
                    lua_gettable(L, we);
                    if (lua_isnumber(L, -1))
                        weapon->tracking_radius =
                            static_cast<f32>(lua_tonumber(L, -1));
                    lua_pop(L, 1);

                    // In seconds. Counts before the projectile's own.
                    lua_pushstring(L, "ProjectileLifetime");
                    lua_gettable(L, we);
                    if (lua_isnumber(L, -1))
                        weapon->projectile_lifetime =
                            static_cast<f32>(lua_tonumber(L, -1));
                    lua_pop(L, 1);

                    // ...and ProjectileLifetimeUsesMultiplier overrides that:
                    // the shot lives for `multiplier` times the flight to the
                    // blueprint's MaxRadius (exe 0x006dd3fb..0x006dd43d, FAF
                    // 0x006d697b). Without a MuzzleVelocity that is for ever.
                    lua_pushstring(L, "ProjectileLifetimeUsesMultiplier");
                    lua_gettable(L, we);
                    const f32 flights =
                        lua_isnumber(L, -1) ? static_cast<f32>(lua_tonumber(L, -1))
                                            : 0.0f;
                    lua_pop(L, 1);
                    if (flights > 0) {
                        weapon->projectile_lifetime =
                            weapon->muzzle_velocity > 0
                                ? weapon->max_range / weapon->muzzle_velocity *
                                      flights
                                : std::numeric_limits<f32>::infinity();
                    }

                    // HighArc takes the steep way, the others the flat one (Moho 0x1021b86c).
                    // The test for ground in the way tells all three apart.
                    lua_pushstring(L, "BallisticArc");
                    lua_gettable(L, we);
                    if (lua_type(L, -1) == LUA_TSTRING) {
                        const std::string arc = lua_tostring(L, -1);
                        weapon->ballistic_arc =
                            arc == "RULEUBA_HighArc"
                                ? sim::BallisticArcRule::HighArc
                            : arc == "RULEUBA_LowArc"
                                ? sim::BallisticArcRule::LowArc
                                : sim::BallisticArcRule::None;
                    }
                    lua_pop(L, 1);

                    // Aim where the target will be. Another thing than the projectile's
                    // Physics.LeadTarget.
                    lua_pushstring(L, "LeadTarget");
                    lua_gettable(L, we);
                    weapon->lead_target =
                        sim::blueprint_bool(L, -1, weapon->lead_target);
                    lua_pop(L, 1);

                    lua_pushstring(L, "FireOnDeath");
                    lua_gettable(L, we);
                    weapon->fire_on_death =
                        sim::blueprint_bool(L, -1, weapon->fire_on_death);
                    lua_pop(L, 1);

                    // Whether the script gives this weapon a turret. Without one it shoots
                    // along its muzzle.
                    lua_pushstring(L, "Turreted");
                    lua_gettable(L, we);
                    weapon->turreted =
                        sim::blueprint_bool(L, -1, weapon->turreted);
                    lua_pop(L, 1);

                    // In degrees: how far off the barrel may be and fire.
                    lua_pushstring(L, "FiringTolerance");
                    lua_gettable(L, we);
                    if (lua_isnumber(L, -1))
                        weapon->firing_tolerance =
                            static_cast<f32>(lua_tonumber(L, -1));
                    lua_pop(L, 1);

                    lua_pushstring(L, "YawOnlyOnTarget");
                    lua_gettable(L, we);
                    weapon->yaw_only_on_target =
                        sim::blueprint_bool(L, -1, weapon->yaw_only_on_target);
                    lua_pop(L, 1);

                    lua_pushstring(L, "ManualFire");
                    lua_gettable(L, we);
                    weapon->manual_fire =
                        sim::blueprint_bool(L, -1, weapon->manual_fire);
                    lua_pop(L, 1);

                    // The weapon that an overcharge order is for.
                    lua_pushstring(L, "OverChargeWeapon");
                    lua_gettable(L, we);
                    weapon->overcharge_weapon =
                        sim::blueprint_bool(L, -1, weapon->overcharge_weapon);
                    lua_pop(L, 1);

                    lua_pushstring(L, "RackBones");
                    lua_gettable(L, we);
                    if (lua_istable(L, -1)) {
                        lua_rawgeti(L, -1, 1); // first rack
                        if (lua_istable(L, -1)) {
                            lua_pushstring(L, "MuzzleBones");
                            lua_gettable(L, -2);
                            if (lua_istable(L, -1)) {
                                lua_rawgeti(L, -1, 1); // first muzzle bone name
                                if (lua_isstring(L, -1))
                                    weapon->muzzle_bone_name = lua_tostring(L, -1);
                                lua_pop(L, 1); // bone name
                            }
                            lua_pop(L, 1); // MuzzleBones
                        }
                        lua_pop(L, 1); // rack[1]
                    }
                    lua_pop(L, 1); // RackBones

                    // In degrees.
                    lua_pushstring(L, "FiringRandomness");
                    lua_gettable(L, we);
                    if (lua_isnumber(L, -1))
                        weapon->firing_randomness = static_cast<f32>(lua_tonumber(L, -1));
                    lua_pop(L, 1);

                    lua_pushstring(L, "ProjectileId");
                    lua_gettable(L, we);
                    if (lua_type(L, -1) == LUA_TSTRING) {
                        std::string pid = lua_tostring(L, -1);
                        std::transform(pid.begin(), pid.end(), pid.begin(),
                                       [](unsigned char c) { return std::tolower(c); });
                        weapon->projectile_bp_id = pid;
                    }
                    lua_pop(L, 1);

                    // No targets until the script names them: retail's weapon
                    // starts with no layer caps (exe 0x006daef6) and
                    // SetValidTargetsForCurrentLayer sets them from the
                    // blueprint's FireTargetLayerCapsTable. Death and dummy
                    // weapons have no table and never pick anything.
                    weapon->fire_target_layer_caps = 0;

                    lua_pushstring(L, "IgnoreIfDisabled");
                    lua_gettable(L, we);
                    weapon->ignore_if_disabled =
                        sim::blueprint_bool(L, -1, weapon->ignore_if_disabled);
                    lua_pop(L, 1);

                    lua_pushstring(L, "CannotAttackGround");
                    lua_gettable(L, we);
                    weapon->cannot_attack_ground =
                        sim::blueprint_bool(L, -1, weapon->cannot_attack_ground);
                    lua_pop(L, 1);

                    lua_pushstring(L, "AttackGroundTries");
                    lua_gettable(L, we);
                    if (lua_isnumber(L, -1))
                        weapon->attack_ground_tries = static_cast<i32>(lua_tonumber(L, -1));
                    lua_pop(L, 1);

                    // The other conditions for a shot.
                    lua_pushstring(L, "HeadingArcCenter");
                    lua_gettable(L, we);
                    if (lua_isnumber(L, -1))
                        weapon->heading_arc_center = static_cast<f32>(lua_tonumber(L, -1));
                    lua_pop(L, 1);

                    lua_pushstring(L, "HeadingArcRange");
                    lua_gettable(L, we);
                    if (lua_isnumber(L, -1))
                        weapon->heading_arc_range = static_cast<f32>(lua_tonumber(L, -1));
                    lua_pop(L, 1);

                    lua_pushstring(L, "AboveWaterFireOnly");
                    lua_gettable(L, we);
                    weapon->above_water_fire_only = sim::blueprint_bool(L, -1, false);
                    lua_pop(L, 1);

                    lua_pushstring(L, "BelowWaterFireOnly");
                    lua_gettable(L, we);
                    weapon->below_water_fire_only = sim::blueprint_bool(L, -1, false);
                    lua_pop(L, 1);

                    lua_pushstring(L, "AboveWaterTargetsOnly");
                    lua_gettable(L, we);
                    weapon->above_water_targets_only =
                        sim::blueprint_bool(L, -1, weapon->above_water_targets_only);
                    lua_pop(L, 1);

                    lua_pushstring(L, "BelowWaterTargetsOnly");
                    lua_gettable(L, we);
                    weapon->below_water_targets_only =
                        sim::blueprint_bool(L, -1, weapon->below_water_targets_only);
                    lua_pop(L, 1);

                    lua_pushstring(L, "CountedProjectile");
                    lua_gettable(L, we);
                    weapon->counted_projectile =
                        sim::blueprint_bool(L, -1, weapon->counted_projectile);
                    lua_pop(L, 1);

                    lua_pushstring(L, "NukeWeapon");
                    lua_gettable(L, we);
                    weapon->nuke_weapon =
                        sim::blueprint_bool(L, -1, weapon->nuke_weapon);
                    lua_pop(L, 1);

                    // How many missiles the silo holds.
                    lua_pushstring(L, "MaxProjectileStorage");
                    lua_gettable(L, we);
                    if (lua_isnumber(L, -1))
                        weapon->max_projectile_storage =
                            static_cast<i32>(lua_tonumber(L, -1));
                    lua_pop(L, 1);

                    // For the projectile's Data: the scout shell of UEL0103 reads these without
                    // asking, so 0 and not nil.
                    lua_pushstring(L, "CameraVisionRadius");
                    lua_gettable(L, we);
                    if (lua_isnumber(L, -1))
                        weapon->camera_vision_radius =
                            static_cast<f32>(lua_tonumber(L, -1));
                    lua_pop(L, 1);

                    lua_pushstring(L, "CameraLifetime");
                    lua_gettable(L, we);
                    if (lua_isnumber(L, -1))
                        weapon->camera_lifetime =
                            static_cast<f32>(lua_tonumber(L, -1));
                    lua_pop(L, 1);

                    // 'RULEWTT_Projectile' makes it a defence against missiles.
                    lua_pushstring(L, "TargetType");
                    lua_gettable(L, we);
                    if (lua_type(L, -1) == LUA_TSTRING) {
                        const std::string tt = lua_tostring(L, -1);
                        if (tt == "RULEWTT_Projectile")
                            weapon->target_kind = sim::Weapon::TargetKind::Projectile;
                        else if (tt == "RULEWTT_Prop")
                            weapon->target_kind = sim::Weapon::TargetKind::Prop;
                    }
                    lua_pop(L, 1);

                    // Category expressions: 'TACTICAL MISSILE' means both.
                    for (auto [key, ref, names] :
                         {std::tuple{"TargetRestrictOnlyAllow", &weapon->target_restrict_allow_ref,
                                     &weapon->only_allowed},
                          std::tuple{"TargetRestrictDisallow", &weapon->target_restrict_disallow_ref,
                                     &weapon->disallowed}}) {
                        lua_pushstring(L, key);
                        lua_gettable(L, we);
                        if (lua_type(L, -1) == LUA_TSTRING) {
                            std::string expr = lua_tostring(L, -1);
                            lua_pop(L, 1);
                            osc::lua::push_parsed_category(L, expr.c_str());
                            *ref = luaL_ref(L, LUA_REGISTRYINDEX);
                            *names = sim::Weapon::Names{osc::lua::parsed_category(L, expr.c_str())};
                        } else {
                            lua_pop(L, 1);
                        }
                    }

                    lua_pushstring(L, "UseFiringSolutionInsteadOfAimBone");
                    lua_gettable(L, we);
                    weapon->use_firing_solution = sim::blueprint_bool(L, -1, false);
                    lua_pop(L, 1);

                    lua_pushstring(L, "NeedToComputeBombDrop");
                    lua_gettable(L, we);
                    weapon->need_compute_bomb_drop = sim::blueprint_bool(
                        L, -1, weapon->need_compute_bomb_drop);
                    lua_pop(L, 1);

                    // How far off the point of release a bomb may still be let go.
                    lua_pushstring(L, "BombDropThreshold");
                    lua_gettable(L, we);
                    if (lua_isnumber(L, -1))
                        weapon->bomb_drop_threshold = static_cast<f32>(lua_tonumber(L, -1));
                    lua_pop(L, 1);

                    lua_pushvalue(L, we);
                    weapon->blueprint_ref = luaL_ref(L, LUA_REGISTRYINDEX);

                    spdlog::debug("  Weapon[{}]: {} range={} dmg={} rof={} vel={}",
                                  wi - 1, weapon->label, weapon->max_range,
                                  weapon->damage, weapon->rate_of_fire,
                                  weapon->muzzle_velocity);

                    unit->add_weapon(std::move(weapon));
                    lua_pop(L, 1);
                }
            }
            lua_pop(L, 2);
        }

        {
            store->push_lua_table(*entry, L);
            lua_pushstring(L, "Economy");
            lua_gettable(L, -2);
            if (lua_istable(L, -1)) {
                lua_pushstring(L, "StorageMass");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1)) unit->economy().storage_mass = lua_tonumber(L, -1);
                lua_pop(L, 1);

                lua_pushstring(L, "StorageEnergy");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1)) unit->economy().storage_energy = lua_tonumber(L, -1);
                lua_pop(L, 1);

                lua_pushstring(L, "ProductionPerSecondMass");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1)) unit->economy().production_mass = lua_tonumber(L, -1);
                lua_pop(L, 1);

                lua_pushstring(L, "ProductionPerSecondEnergy");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1)) unit->economy().production_energy = lua_tonumber(L, -1);
                lua_pop(L, 1);

                lua_pushstring(L, "MaintenanceConsumptionPerSecondEnergy");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1)) unit->economy().consumption_energy = lua_tonumber(L, -1);
                lua_pop(L, 1);

                lua_pushstring(L, "ConsumptionPerSecondMass");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1)) unit->economy().consumption_mass = lua_tonumber(L, -1);
                lua_pop(L, 1);

                lua_pushstring(L, "NaturalProducer");
                lua_gettable(L, -2);
                unit->economy().natural_producer = lua_toboolean(L, -1) != 0;
                lua_pop(L, 1);

                if (unit->economy().production_mass > 0.0 ||
                    unit->economy().production_energy > 0.0)
                    unit->economy().production_active = true;
                if (unit->economy().consumption_energy > 0.0 ||
                    unit->economy().consumption_mass > 0.0)
                    unit->economy().consumption_active = true;

                // What the unit itself costs.
                lua_pushstring(L, "BuildCostMass");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1))
                    unit->set_own_build_cost_mass(lua_tonumber(L, -1));
                lua_pop(L, 1);

                lua_pushstring(L, "BuildCostEnergy");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1))
                    unit->set_own_build_cost_energy(lua_tonumber(L, -1));
                lua_pop(L, 1);
            }
            lua_pop(L, 2);
        }

        // Kept on the unit, because it is asked for when the unit is gone, too.
        unit->set_cap_cost(cap_cost_of(L, *sim, bp_id));

        {
            store->push_lua_table(*entry, L);
            lua_pushstring(L, "CategoriesHash");
            lua_gettable(L, -2);
            if (lua_istable(L, -1)) {
                int hash_tbl = lua_gettop(L);
                lua_pushnil(L);
                while (lua_next(L, hash_tbl) != 0) {
                    if (lua_isstring(L, -2)) {
                        std::string key = lua_tostring(L, -2);
                        unit->add_category(key);
                    }
                    lua_pop(L, 1);
                }
            }
            lua_pop(L, 2);
        }

        // What the unit can be ordered and switched. The scripts only add to it later. A key
        // may be there and false.
        {
            store->push_lua_table(*entry, L);
            lua_pushstring(L, "General");
            lua_gettable(L, -2);
            if (lua_istable(L, -1)) {
                const int general = lua_gettop(L);
                struct CapField {
                    const char* field;
                    void (sim::Unit::*add)(const std::string&);
                };
                static const CapField kCapFields[] = {
                    {"CommandCaps", &sim::Unit::add_command_cap},
                    {"ToggleCaps",  &sim::Unit::add_toggle_cap},
                };
                for (const auto& cf : kCapFields) {
                    lua_pushstring(L, cf.field);
                    lua_gettable(L, general);
                    if (lua_istable(L, -1)) {
                        lua_pushnil(L);
                        while (lua_next(L, -2) != 0) {
                            if (lua_isstring(L, -2) && sim::blueprint_bool(L, -1, false))
                                ((*unit).*cf.add)(lua_tostring(L, -2));
                            lua_pop(L, 1); // value, keep key
                        }
                    }
                    lua_pop(L, 1); // caps table or nil
                }
            }
            lua_pop(L, 2); // General + bp
            // For RestoreCommandCaps.
            unit->snapshot_command_caps();
            // For RestoreToggleCaps.
            unit->snapshot_toggle_caps();
        }

        // The higher tiers of a commander are for its script to restrict (OnCreate).

        {
            store->push_lua_table(*entry, L);
            lua_pushstring(L, "Economy");
            lua_gettable(L, -2);
            if (lua_istable(L, -1)) {
                lua_pushstring(L, "BuildRate");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1))
                    unit->set_build_rate(static_cast<f32>(lua_tonumber(L, -1)));
                lua_pop(L, 1);
            }
            lua_pop(L, 2);
        }

        // For the AI's questions.
        {
            store->push_lua_table(*entry, L);
            lua_pushstring(L, "Defense");
            lua_gettable(L, -2);
            if (lua_istable(L, -1)) {
                lua_pushstring(L, "SurfaceThreatLevel");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1))
                    unit->set_surface_threat(static_cast<f32>(lua_tonumber(L, -1)));
                lua_pop(L, 1);

                lua_pushstring(L, "AirThreatLevel");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1))
                    unit->set_air_threat(static_cast<f32>(lua_tonumber(L, -1)));
                lua_pop(L, 1);

                lua_pushstring(L, "SubThreatLevel");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1))
                    unit->set_sub_threat(static_cast<f32>(lua_tonumber(L, -1)));
                lua_pop(L, 1);

                lua_pushstring(L, "EconomyThreatLevel");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1))
                    unit->set_economy_threat(static_cast<f32>(lua_tonumber(L, -1)));
                lua_pop(L, 1);

                lua_pushstring(L, "ArmorType");
                lua_gettable(L, -2);
                if (lua_type(L, -1) == LUA_TSTRING)
                    unit->set_armor_type(lua_tostring(L, -1));
                lua_pop(L, 1);

                lua_pushstring(L, "RegenRate");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1))
                    unit->set_regen_rate(static_cast<f32>(lua_tonumber(L, -1)));
                lua_pop(L, 1);
            }
            lua_pop(L, 2);
        }

        // In ogrids.
        {
            store->push_lua_table(*entry, L);
            lua_pushstring(L, "Footprint");
            lua_gettable(L, -2);
            if (lua_istable(L, -1)) {
                f32 sx = 0, sz = 0;
                lua_pushstring(L, "SizeX");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1)) sx = static_cast<f32>(lua_tonumber(L, -1));
                lua_pop(L, 1);
                lua_pushstring(L, "SizeZ");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1)) sz = static_cast<f32>(lua_tonumber(L, -1));
                lua_pop(L, 1);
                unit->set_footprint_size(sx, sz);
                layer_footprint.size_x = sx;
                layer_footprint.size_z = sz;
                const std::pair<const char*, f32*> depths[] = {
                    {"MaxSlope", &layer_footprint.max_slope},
                    {"MinWaterDepth", &layer_footprint.min_water_depth},
                    {"MaxWaterDepth", &layer_footprint.max_water_depth}};
                for (auto [name, value] : depths) {
                    lua_pushstring(L, name);
                    lua_gettable(L, -2);
                    if (lua_isnumber(L, -1))
                        *value = static_cast<f32>(lua_tonumber(L, -1));
                    lua_pop(L, 1);
                }
                lua_pushstring(L, "Flags");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1))
                    unit->set_footprint_flags(static_cast<u8>(lua_tonumber(L, -1)));
                lua_pop(L, 1);
                lua_pushstring(L, "OccupancyCaps");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1))
                    walked_caps = static_cast<u8>(lua_tonumber(L, -1));
                lua_pop(L, 1);
            }
            lua_pop(L, 2);
        }

        // AltFootprint: the same fields, see Unit::use_alt_footprint.
        {
            store->push_lua_table(*entry, L);
            lua_pushstring(L, "AltFootprint");
            lua_gettable(L, -2);
            if (lua_istable(L, -1)) {
                const auto number = [&](const char* name, f32 other) {
                    lua_pushstring(L, name);
                    lua_gettable(L, -2);
                    const f32 v = lua_isnumber(L, -1) ? static_cast<f32>(lua_tonumber(L, -1)) : other;
                    lua_pop(L, 1);
                    return v;
                };
                const auto byte = [&](const char* name, f32 other) {
                    return static_cast<u8>(std::clamp(std::ceil(number(name, other)), 0.f, 255.f));
                };
                map::Footprint alt;
                alt.size_x = byte("SizeX", 1);
                alt.size_z = byte("SizeZ", 1);
                alt.caps = byte("OccupancyCaps", 0);
                alt.flags = byte("Flags", 0);
                alt.max_slope = number("MaxSlope", 0);
                alt.min_water_depth = number("MinWaterDepth", 0);
                alt.max_water_depth = number("MaxWaterDepth", 0);
                unit->set_alt_footprint(alt);
            }
            lua_pop(L, 2);
        }

        // Its mass for pushing: SizeX * SizeY * SizeZ * AverageDensity (0.49 if not stated).
        {
            store->push_lua_table(*entry, L);
            f32 sx = 1, sy = 1, sz = 1, density = 0.49f; // (exe 0x005187a5 to 0x005187ca)
            const char* keys[4] = {"SizeX", "SizeY", "SizeZ", "AverageDensity"};
            f32* out[4] = {&sx, &sy, &sz, &density};
            for (int i = 0; i < 4; ++i) {
                lua_pushstring(L, keys[i]);
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1))
                    *out[i] = static_cast<f32>(lua_tonumber(L, -1));
                lua_pop(L, 1);
            }
            lua_pop(L, 1);
            const f32 m = sx * sy * sz * density;
            // Never without a mass.
            unit->set_collision_mass(m > 0.0f ? m : 1.0f);
            // The body's own size, not the visible one of Physics.MeshExtents.
            unit->set_blueprint_size(sx, sy, sz);
            auto& destination = unit->air_destination_parameters();
            destination.inertia = {};
            destination.centre_of_mass = {};
            store->push_lua_table(*entry, L);
            const std::pair<const char*, f32*> inertia_fields[] = {
                {"InertiaTensorX", &destination.inertia.x},
                {"InertiaTensorY", &destination.inertia.y},
                {"InertiaTensorZ", &destination.inertia.z},
                {"CollisionOffsetX", &destination.centre_of_mass.x},
                {"CollisionOffsetY", &destination.centre_of_mass.y},
                {"CollisionOffsetZ", &destination.centre_of_mass.z}};
            for (auto [name, value] : inertia_fields) {
                lua_pushstring(L, name);
                lua_rawget(L, -2);
                if (lua_isnumber(L, -1)) *value=static_cast<f32>(lua_tonumber(L, -1));
                lua_pop(L, 1);
            }
            lua_pop(L, 1);
            unit->set_blueprint_collision_offset(destination.centre_of_mass);
            destination.centre_of_mass.y+=sy*.5f;
            // If one of the three is 0, all are worked out from the size (Moho 0x10100b83).
            if (destination.inertia.x*destination.inertia.y*destination.inertia.z == 0)
                destination.inertia = {(sy*sy+sz*sz)/12, (sx*sx+sz*sz)/12,
                                       (sx*sx+sy*sy)/12};
        }

        // The bones that a weapon may aim at; without any it is the middle.
        {
            store->push_lua_table(*entry, L);
            lua_pushstring(L, "AI");
            lua_gettable(L, -2);
            if (lua_istable(L, -1)) {
                lua_pushstring(L, "TargetBones");
                lua_gettable(L, -2);
                if (lua_istable(L, -1)) {
                    std::vector<std::string> bones;
                    // The number of entries; lua_strlen would be for text.
                    const int n = luaL_getn(L, -1);
                    for (int i = 1; i <= n; ++i) {
                        lua_rawgeti(L, -1, i);
                        if (lua_type(L, -1) == LUA_TSTRING)
                            bones.emplace_back(lua_tostring(L, -1));
                        lua_pop(L, 1);
                    }
                    if (!bones.empty()) unit->set_target_bones(std::move(bones));
                }
                lua_pop(L, 1);
                lua_pushstring(L, "NeedUnpack");
                lua_gettable(L, -2);
                unit->set_need_unpack(sim::blueprint_bool(L, -1, false));
                lua_pop(L, 1);
                lua_pushstring(L, "AttackAngle");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1))
                    unit->set_attack_angle(static_cast<f32>(lua_tonumber(L, -1)));
                lua_pop(L, 1);
            }
            lua_pop(L, 2);
        }

        // The size of the visible body, for the mouse.
        {
            store->push_lua_table(*entry, L);
            lua_pushstring(L, "Physics");
            lua_gettable(L, -2);
            if (lua_istable(L, -1)) {
                f32 ex = 0, ey = 0, ez = 0;
                const char* keys[3] = {"MeshExtentsX", "MeshExtentsY",
                                       "MeshExtentsZ"};
                f32* out[3] = {&ex, &ey, &ez};
                for (int i = 0; i < 3; ++i) {
                    lua_pushstring(L, keys[i]);
                    lua_gettable(L, -2);
                    if (lua_isnumber(L, -1))
                        *out[i] = static_cast<f32>(lua_tonumber(L, -1));
                    lua_pop(L, 1);
                }
                unit->set_mesh_extents(ex, ey, ez);
            }
            lua_pop(L, 2);
        }

        // The body for contacts and shots.
        apply_blueprint_collision(L, *unit, store, unit->blueprint_id());

        {
            store->push_lua_table(*entry, L);
            lua_pushstring(L, "Physics");
            lua_gettable(L, -2);
            if (lua_istable(L, -1)) {
                f32 ssx = 0, ssz = 0, sox = 0, soz = 0;
                lua_pushstring(L, "SkirtSizeX");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1)) ssx = static_cast<f32>(lua_tonumber(L, -1));
                lua_pop(L, 1);
                lua_pushstring(L, "SkirtSizeZ");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1)) ssz = static_cast<f32>(lua_tonumber(L, -1));
                lua_pop(L, 1);
                lua_pushstring(L, "SkirtOffsetX");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1)) sox = static_cast<f32>(lua_tonumber(L, -1));
                lua_pop(L, 1);
                lua_pushstring(L, "SkirtOffsetZ");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1)) soz = static_cast<f32>(lua_tonumber(L, -1));
                lua_pop(L, 1);
                unit->set_skirt(ssx, ssz, sox, soz);
            }
            lua_pop(L, 2);
        }

        // With raw reads, so no metamethod runs.
        {
            store->push_lua_table(*entry, L);
            if (lua_istable(L, -1)) {
                lua_pushstring(L, "Transport");
                lua_rawget(L, -2);
                if (lua_istable(L, -1)) {
                    lua_pushstring(L, "Class1Capacity");
                    lua_rawget(L, -2);
                    if (lua_isnumber(L, -1))
                        unit->set_transport_capacity(static_cast<i32>(lua_tonumber(L, -1)));
                    lua_pop(L, 1);

                    lua_pushstring(L, "TransportClass");
                    lua_rawget(L, -2);
                    if (lua_isnumber(L, -1))
                        unit->set_transport_class(static_cast<i32>(lua_tonumber(L, -1)));
                    lua_pop(L, 1);

                    // The values are repeated here, because these are raw reads.
                    auto read_int = [&](const char* key, i32 dflt) {
                        lua_pushstring(L, key);
                        lua_rawget(L, -2);
                        const i32 v =
                            lua_isnumber(L, -1)
                                ? static_cast<i32>(lua_tonumber(L, -1))
                                : dflt;
                        lua_pop(L, 1);
                        return v;
                    };
                    unit->set_class_generic_up_to(
                        read_int("ClassGenericUpTo", 0));
                    unit->set_class_attach_size(2,
                                                read_int("Class2AttachSize", 2));
                    unit->set_class_attach_size(3,
                                                read_int("Class3AttachSize", 6));
                    unit->set_class_attach_size(4,
                                                read_int("Class4AttachSize", 1));
                    unit->set_class_attach_size(5,
                                                read_int("ClassSAttachSize", 0));

                    // A carrier's store counts units, whatever their class (Moho 0x101d46c0).
                    // It has nothing to do with bones.
                    unit->set_storage_slots(read_int("StorageSlots", 0));
                    unit->set_docking_slots(read_int("DockingSlots", 0));
                }
                lua_pop(L, 1); // pop Transport (or nil)
            }
            lua_pop(L, 1); // pop bp table
        }

        // VisionRadius, RadarRadius and so on.
        {
            store->push_lua_table(*entry, L);
            lua_pushstring(L, "Intel");
            lua_rawget(L, -2);
            if (lua_istable(L, -1)) {
                struct IntelField {
                    const char* bp_field;
                    const char* intel_type;
                };
                static const IntelField fields[] = {
                    {"VisionRadius", "Vision"},
                    {"WaterVisionRadius", "WaterVision"},
                    {"RadarRadius", "Radar"},
                    {"SonarRadius", "Sonar"},
                    {"OmniRadius", "Omni"},
                };
                for (auto& f : fields) {
                    lua_pushstring(L, f.bp_field);
                    lua_rawget(L, -2);
                    if (lua_isnumber(L, -1)) {
                        f32 r = static_cast<f32>(lua_tonumber(L, -1));
                        if (r > 0.0f) unit->init_intel(f.intel_type, r);
                    }
                    lua_pop(L, 1);
                }

                // Cloak and stealth are only yes or no in the blueprint, so they are declared
                // with a radius of 0. No script declares them, and only what is declared can be
                // switched on.
                struct IntelFlag {
                    const char* bp_field;
                    const char* intel_type;
                    bool is_radius;
                };
                static const IntelFlag flags[] = {
                    {"Cloak",                    "Cloak",             false},
                    {"RadarStealth",             "RadarStealth",      false},
                    {"SonarStealth",             "SonarStealth",      false},
                    {"CloakFieldRadius",         "CloakField",        true},
                    {"RadarStealthFieldRadius",  "RadarStealthField", true},
                    {"SonarStealthFieldRadius",  "SonarStealthField", true},
                };
                for (auto& f : flags) {
                    lua_pushstring(L, f.bp_field);
                    lua_rawget(L, -2);
                    if (f.is_radius) {
                        if (lua_isnumber(L, -1)) {
                            f32 r = static_cast<f32>(lua_tonumber(L, -1));
                            if (r > 0.0f) unit->init_intel(f.intel_type, r);
                        }
                    } else if (sim::blueprint_bool(L, -1, false)) {
                        unit->init_intel(f.intel_type, 0.0f);
                    }
                    lua_pop(L, 1);
                }
            }
            // It has the intel "Jammer" if it makes decoys at any distance (exe
            // 0x00775407).
            if (lua_istable(L, -1)) {
                const int intel = lua_gettop(L);
                const auto whole = [&](int table, const char* field) {
                    lua_pushstring(L, field);
                    lua_rawget(L, table);
                    const i32 n = lua_isnumber(L, -1) ? static_cast<i32>(lua_tonumber(L, -1)) : 0;
                    lua_pop(L, 1);
                    return std::max(0, n);
                };
                sim::Unit::Jammer jammer;
                jammer.blips = static_cast<u8>(whole(intel, "JammerBlips"));
                lua_pushstring(L, "JamRadius");
                lua_rawget(L, intel);
                if (lua_istable(L, -1)) {
                    const int radius = lua_gettop(L);
                    jammer.min_radius = whole(radius, "Min");
                    jammer.max_radius = whole(radius, "Max");
                }
                lua_pop(L, 1);
                if (jammer.blips > 0 && jammer.max_radius > 0) {
                    unit->set_jammer(jammer);
                    unit->init_intel("Jammer", static_cast<f32>(jammer.max_radius));
                }
            }
            lua_pop(L, 2); // pop Intel (or nil) + bp table
        }

        // The motion type decides about the layer.
        {
            store->push_lua_table(*entry, L);
            lua_pushstring(L, "Physics");
            lua_gettable(L, -2);
            if (lua_istable(L, -1)) {
                const auto flag = [&](const char* name) {
                    lua_pushstring(L, name);
                    lua_gettable(L, -2);
                    const bool on = sim::blueprint_bool(L, -1, false);
                    lua_pop(L, 1);
                    return on;
                };
                unit->set_stance(flag("StandUpright"), flag("SinkLower"));
                lua_pushstring(L, "RaisedPlatforms");
                lua_gettable(L, -2);
                if (lua_istable(L, -1)) {
                    std::vector<f32> corners;
                    for (int i = 1;; ++i) {
                        lua_rawgeti(L, -1, i);
                        const bool more = lua_isnumber(L, -1) != 0;
                        if (more) corners.push_back(static_cast<f32>(lua_tonumber(L, -1)));
                        lua_pop(L, 1);
                        if (!more) break;
                    }
                    if (corners.size() >= 12) unit->set_raised_platforms(std::move(corners));
                }
                lua_pop(L, 1);
                lua_pushstring(L, "MotionType");
                lua_gettable(L, -2);
                if (lua_isstring(L, -1)) {
                    std::string mt = lua_tostring(L, -1);
                    unit->set_motion_type(mt);
                    if (mt == "RULEUMT_Air") unit->set_layer("Air");
                    else if (mt == "RULEUMT_Water" || mt == "RULEUMT_SurfacingSub")
                        unit->set_layer("Water"); // without a terrain to ask
                }
                lua_pop(L, 1);

                lua_pushstring(L, "Elevation");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1))
                    elevation = static_cast<f32>(lua_tonumber(L, -1));
                lua_pop(L, 1);

                // Without a motion type the build layers are the unit's
                // occupancy caps; see starting_layer below.
                lua_pushstring(L, "BuildOnLayerCaps");
                lua_gettable(L, -2);
                if (lua_istable(L, -1)) {
                    u8 caps = 0;
                    for (const char* name :
                         {"Land", "Seabed", "Sub", "Water", "Air", "Orbit"}) {
                        lua_pushfstring(L, "LAYER_%s", name);
                        lua_gettable(L, -2);
                        if (sim::blueprint_bool(L, -1, false))
                            caps |= sim::layer_to_bit(name);
                        lua_pop(L, 1);
                    }
                    layer_footprint.occupancy_caps = caps;
                }
                lua_pop(L, 1);

                // In degrees a second. Aircraft have Air.TurnSpeed instead.
                lua_pushstring(L, "TurnRate");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1)) {
                    f32 deg = static_cast<f32>(lua_tonumber(L, -1));
                    unit->set_surface_turn_rate_degrees(deg);
                }
                lua_pop(L, 1);
                lua_pushstring(L, "TurnFacingRate");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1))
                    unit->set_turn_facing_rate(
                        static_cast<f32>(lua_tonumber(L, -1)));
                lua_pop(L, 1);
            }
            lua_pop(L, 2);
        }

        immobile = unit->motion_type().empty() ||
                   unit->motion_type() == "RULEUMT_None";
        // One rule for all, but for aircraft, which keep Air from above.
        if (!unit->is_air_unit() && sim->terrain()) {
            layer_footprint.experimental = unit->has_category("EXPERIMENTAL");
            layer_footprint.ferry_beacon = unit->has_category("FERRYBEACON");
            if (!immobile) {
                // A product is created on the middle of its factory (0x101e4462),
                // whose own footprint refuses it the factory's layer.
                layer_footprint.occupancy_caps =
                    sim::motion_type_layers(unit->motion_type());
                requested_layer = 0;
            }
            unit->set_layer(sim::starting_layer(layer_footprint, requested_layer,
                                                x, z, *sim->terrain()));
        }

        // The ground it needs: a unit that cannot move takes its build layers
        // (DLL 0x1010de52), and no speed is no motion type (0x1010dcd7).
        unit->set_ground_needs(immobile || unit->max_speed() == 0
                                   ? layer_footprint.occupancy_caps : walked_caps,
                               layer_footprint.max_slope, layer_footprint.min_water_depth,
                               layer_footprint.max_water_depth);

        // Physics.Elevation of naval units: where they ride, or dive to. What hovers does
        // it that high above the ground.
        if (unit->is_naval() || unit->is_hover()) {
            store->push_lua_table(*entry, L);
            lua_pushstring(L, "Physics");
            lua_gettable(L, -2);
            if (lua_istable(L, -1)) {
                lua_pushstring(L, "Elevation");
                lua_gettable(L, -2);
                if (lua_isnumber(L, -1) || unit->is_hover()) // 0 for one that says nothing
                    unit->set_elevation_target(static_cast<f32>(lua_tonumber(L, -1)));
                lua_pop(L, 1);
            }
            lua_pop(L, 2);
        }

        if (unit->is_air_unit()) {
            store->push_lua_table(*entry, L);
            lua_pushstring(L, "Physics");
            lua_rawget(L, -2);
            if (lua_istable(L, -1)) {
                lua_pushstring(L, "Elevation");
                lua_rawget(L, -2);
                if (lua_isnumber(L, -1)) {
                    unit->set_elevation_target(static_cast<f32>(lua_tonumber(L, -1)));
                }
                lua_pop(L, 1);
                // Without one of its own it attacks at its flying height (Moho 0x1010dceb).
                lua_pushstring(L, "AttackElevation");
                lua_rawget(L, -2);
                const f32 attack = lua_isnumber(L, -1) ? static_cast<f32>(lua_tonumber(L, -1)) : 0.0f;
                unit->set_attack_elevation(attack != 0 ? attack : unit->elevation_target());
                lua_pop(L, 1);
                lua_pushstring(L,"GroundCollisionOffset"); lua_rawget(L,-2);
                if (lua_isnumber(L,-1))
                    unit->set_ground_collision_offset(static_cast<f32>(lua_tonumber(L,-1)));
                lua_pop(L,1);
            }
            lua_pop(L, 2); // Physics table (or nil) + bp table
        }

        if (unit->is_air_unit()) {
            store->push_lua_table(*entry, L);
            lua_pushstring(L, "Air");
            lua_rawget(L, -2);
            if (lua_istable(L, -1)) {
                auto read_air_number = [&](const char* field, auto setter) {
                    lua_pushstring(L, field);
                    lua_rawget(L, -2);
                    if (lua_isnumber(L, -1))
                        setter(static_cast<f32>(lua_tonumber(L, -1)));
                    lua_pop(L, 1);
                };

                lua_pushstring(L, "Winged");
                lua_rawget(L, -2);
                unit->set_air_winged(sim::blueprint_bool(L, -1, false));
                lua_pop(L, 1);
                lua_pushstring(L,"CanFlyLow"); lua_rawget(L,-2);
                unit->set_air_can_fly_low(sim::blueprint_bool(L, -1, false));
                lua_pop(L,1);

                // How it attacks and when it lands.
                auto& destination=unit->air_destination_parameters();
                lua_pushstring(L,"BankForward"); lua_rawget(L,-2);
                destination.bank_forward = sim::blueprint_bool(L, -1, false);
                lua_pop(L,1);
                const std::pair<const char*, f32*> gains[] = {
                    {"KMove", &destination.move}, {"KMoveDamping", &destination.move_damping},
                    {"KLift", &destination.lift}, {"KLiftDamping", &destination.lift_damping},
                    {"KTurn", &destination.turn}, {"KTurnDamping", &destination.turn_damping},
                    {"KRoll", &destination.roll}, {"KRollDamping", &destination.roll_damping},
                    {"StartTurnDistance", &destination.start_turn_distance},
                    {"LiftFactor", &destination.lift_factor}};
                for (auto [name, value] : gains)
                    read_air_number(name, [value](f32 v) { *value=v; });
                read_air_number("TransportHoverHeight", [&](f32 v) {
                    unit->set_transport_hover_height(v);
                });
                read_air_number("AutoLandTime", [&](f32 v) {
                    unit->set_auto_land_time(v);
                });
                read_air_number("MinAirspeed", [&](f32 v) {
                    unit->set_min_airspeed(v);
                });
                read_air_number("CombatTurnSpeed", [&](f32 v) {
                    unit->set_combat_turn_speed(v);
                });
                read_air_number("LiftFactor", [&](f32 v) {
                    if (v > 0) unit->set_climb_rate(v);
                });
                read_air_number("BankFactor", [&](f32 v) {
                    unit->set_bank_factor(v);
                });
                read_air_number("EngageDistance", [&](f32 v) {
                    unit->set_engage_distance(v);
                });
                read_air_number("BreakOffTrigger", [&](f32 v) {
                    unit->set_break_off_trigger(v);
                });
                read_air_number("BreakOffDistance", [&](f32 v) {
                    unit->set_break_off_distance(v);
                });
                read_air_number("CirclingTurnMult", [&](f32 v) {
                    unit->set_circling_turn_mult(v);
                });
                read_air_number("CirclingRadiusChangeMinRatio", [&](f32 v) {
                    unit->set_circling_radius_min_ratio(v);
                });
                read_air_number("CirclingRadiusChangeMaxRatio", [&](f32 v) {
                    unit->set_circling_radius_max_ratio(v);
                });
                {
                    auto& combat = unit->air_combat_blueprint();
                    for (const auto& [name, value] : {
                             std::pair{"RandomBreakOffDistanceMult", &combat.random_break_off_distance_mult},
                             {"SustainedTurnThreshold", &combat.sustained_turn_threshold},
                             {"TightTurnMultiplier", &combat.tight_turn_multiplier},
                             {"RandomMinChangeCombatStateTime", &combat.random_min_change_combat_state_time},
                             {"RandomMaxChangeCombatStateTime", &combat.random_max_change_combat_state_time},
                             {"PredictAheadForBombDrop", &combat.predict_ahead_for_bomb_drop},
                             {"CirclingRadiusChangeMinRatio", &combat.circling_radius_change_min_ratio},
                             {"CirclingRadiusChangeMaxRatio", &combat.circling_radius_change_max_ratio},
                             {"CirclingRadiusVsAirMult", &combat.circling_radius_vs_air_mult},
                             {"CirclingElevationChangeRatio", &combat.circling_elevation_change_ratio},
                             {"CirclingFlightChangeFrequency", &combat.circling_flight_change_frequency}})
                        read_air_number(name, [value = value](f32 v) { *value = v; });
                    const auto read_air_bool = [&](const char* name, bool unless) {
                        lua_pushstring(L, name);
                        lua_gettable(L, -2);
                        const bool b = sim::blueprint_bool(L, -1, unless);
                        lua_pop(L, 1);
                        return b;
                    };
                    combat.break_off_if_near_new_target = read_air_bool("BreakOffIfNearNewTarget", false);
                    combat.circling_dir_change = read_air_bool("CirclingDirChange", true);
                    unit->set_hover_over_attack(read_air_bool("HoverOverAttack", false));
                }

                lua_pushstring(L, "MaxAirspeed");
                lua_rawget(L, -2);
                if (lua_isnumber(L, -1))
                    unit->set_max_airspeed(static_cast<f32>(lua_tonumber(L, -1)));
                lua_pop(L, 1);

                // In radians a second already, unlike Physics.TurnRate. 1 if not stated (Moho
                // 0x1010d960). In degrees an aircraft would never come round to its goal.
                lua_pushstring(L, "TurnSpeed");
                lua_rawget(L, -2);
                if (lua_isnumber(L, -1)) {
                    unit->set_turn_rate_rad(static_cast<f32>(lua_tonumber(L, -1)));
                }
                lua_pop(L, 1);

            }
            lua_pop(L, 2); // Air table (or nil) + bp table

            if (unit->max_airspeed() <= 0 && unit->max_speed() > 0)
                unit->set_max_airspeed(unit->max_speed());
            if (unit->turn_rate_rad() <= 0)
                unit->set_turn_rate_rad(1.0f); // retail Air+0x10 default
        }

        // The damage of a crash comes from the Death weapon and the scripts; the blueprint has
        // no field for it.

        // Physics +0x8c and +0x90, AI +0x5c.
        if (unit->is_air_unit()) {
            store->push_lua_table(*entry, L);
            lua_pushstring(L, "Physics");
            lua_rawget(L, -2);
            if (lua_istable(L, -1)) {
                lua_pushstring(L, "FuelUseTime");
                lua_rawget(L, -2);
                if (lua_isnumber(L, -1)) {
                    f32 t = static_cast<f32>(lua_tonumber(L, -1));
                    unit->set_fuel_use_time(t);
                    if (t > 0) unit->set_fuel_ratio(1.0f); // start with full fuel
                    // A FuelUseTime of 0 means that it needs none.
                }
                lua_pop(L, 1);
                lua_pushstring(L, "FuelRechargeRate");
                lua_rawget(L, -2);
                if (lua_isnumber(L, -1))
                    unit->set_fuel_recharge_rate(static_cast<f32>(lua_tonumber(L, -1)));
                lua_pop(L, 1);
            }
            lua_pop(L, 2); // Physics table (or nil) + bp table
        }
        store->push_lua_table(*entry, L);
        lua_pushstring(L, "AI");
        lua_rawget(L, -2);
        if (lua_istable(L, -1)) {
            lua_pushstring(L, "RefuelingMultiplier");
            lua_rawget(L, -2);
            if (lua_isnumber(L, -1))
                unit->set_refueling_multiplier(static_cast<f32>(lua_tonumber(L, -1)));
            lua_pop(L, 1);
            lua_pushstring(L, "GuardScanRadius");
            lua_rawget(L, -2);
            if (lua_isnumber(L, -1))
                unit->set_guard_scan_radius(static_cast<f32>(lua_tonumber(L, -1)));
            lua_pop(L, 1);
            lua_pushstring(L, "BeaconName");
            lua_rawget(L, -2);
            if (lua_isstring(L, -1)) unit->set_beacon_name(lua_tostring(L, -1));
            lua_pop(L, 1);
            lua_pushstring(L, "InitialAutoMode");
            lua_rawget(L, -2);
            unit->set_initial_auto_mode(sim::blueprint_bool(L, -1, false));
            lua_pop(L, 1);
            lua_pushstring(L, "StagingPlatformScanRadius");
            lua_rawget(L, -2);
            if (lua_isnumber(L, -1))
                unit->set_staging_scan_radius(static_cast<f32>(lua_tonumber(L, -1)));
            lua_pop(L, 1);
            auto number=[&](const char* key) {
                lua_pushstring(L,key); lua_rawget(L,-2);
                const auto value=lua_isnumber(L,-1) ? static_cast<f32>(lua_tonumber(L,-1)) : 0;
                lua_pop(L,1); return value;
            };
            const auto amount=number("RefuelingRepairAmount");
            const auto energy=number("RepairConsumeEnergy");
            const auto mass=number("RepairConsumeMass");
            unit->set_staging_repair(amount,energy,mass);
        }
        lua_pop(L, 2);
    }

    auto* bc = sim->bone_cache();
    if (bc) {
        unit->set_bone_data(bc->get(bp_id, L));
        unit->init_animated_bones();
    }

    u32 id = sim->entity_registry().register_entity(std::move(unit));
    auto* unit_ptr = static_cast<sim::Unit*>(sim->entity_registry().find(id));
    unit_ptr->navigator().set_sim_state(sim);

    // Before OnStartBeingBuilt, as in retail (Moho 0x1028604d). A finished unit is counted
    // after OnStopBeingBuilt instead.
    if (being_built) {
        if (auto* brain = sim->get_army(army))
            brain->on_unit_created_incomplete(*unit_ptr);
    }

    // Now that the unit has its id.
    for (i32 wi = 0; wi < unit_ptr->weapon_count(); ++wi) {
        auto* w = unit_ptr->get_weapon(wi);
        if (w) w->owner_entity_id = id;
    }

    // The unit's table.
    lua_newtable(L);
    int unit_tbl = lua_gettop(L);

    // Its script class: that of /units/<id>/<id>_script.lua, else the base class, else only the
    // engine's methods.
    bool mt_set = false;
    {
        std::string script_path;
        std::string script_class = "TypeClass";
        bool explicit_class = false;
        if (store) {
            if (auto* bp_entry = store->find(bp_id)) {
                script_path = store->get_string_field(*bp_entry, "ScriptModule", L)
                                  .value_or("");
                const auto name = store->get_string_field(*bp_entry, "ScriptClass", L);
                if (name && !name->empty()) {
                    script_class = *name;
                    explicit_class = true;
                }
            }
        }
        const bool explicit_module = !script_path.empty();
        if (!explicit_module)
            script_path = std::string("/units/") + bp_id + "/" + bp_id + "_script.lua";
        auto* vfs = osc::lua::LuaState::get_vfs(L);
        if (!explicit_module && vfs && !vfs->file_exists(script_path) && store) {
            if (auto* bp_entry = store->find(bp_id)) {
                const std::string& source = bp_entry->source;
                const std::size_t us = source.rfind('_');
                if (us != std::string::npos) {
                    const std::string derived =
                        source.substr(0, us) + "_script.lua";
                    if (derived != script_path && vfs->file_exists(derived))
                        script_path = derived;
                }
            }
        }
        if (vfs && vfs->file_exists(script_path)) {
            lua_getglobal(L, "import");
            if (lua_isfunction(L, -1)) {
                lua_pushstring(L, script_path.c_str());
                if (lua_pcall(L, 1, 1, 0) == 0 && lua_istable(L, -1)) {
                    // The module is on the stack above the unit's table.
                    std::string upper = bp_id;
                    for (auto& c : upper)
                        c = static_cast<char>(
                            std::toupper(static_cast<unsigned char>(c)));
                    // The class is the module's TypeClass, whatever the file calls it itself; a
                    // blueprint may name another one in ScriptClass. A raw read, because a name
                    // that a module lacks raises an error. A class that is named and missing is
                    // not replaced by TypeClass: retail takes the base class then.
                    lua_pushstring(L, script_class.c_str());
                    lua_rawget(L, -2); // stack: [unit_tbl][module][class]
                    bool by_name = false;
                    if (!lua_istable(L, -1) && !explicit_class) {
                        lua_pop(L, 1); // nil TypeClass
                        lua_pushstring(L, upper.c_str());
                        lua_rawget(L, -2); // stack: [unit_tbl][module][class]
                        by_name = true;
                    }
                    if (lua_istable(L, -1)) {
                        lua_setmetatable(L, unit_tbl); // pops class
                        mt_set = true;
                        if (by_name) {
                            g_unit_census.by_name++;
                            g_unit_census.by_name_bps.insert(bp_id);
                            spdlog::debug("CreateUnit: {} uses script class {}",
                                          bp_id, upper);
                        } else {
                            g_unit_census.typeclass++;
                            g_unit_census.typeclass_bps.insert(bp_id);
                            spdlog::debug("CreateUnit: {} uses script class {}",
                                          bp_id, script_class);
                        }
                    } else {
                        lua_pop(L, 1); // nil
                        g_unit_census.fallback++;
                        g_unit_census.fallback_bps.insert(bp_id);
                        static std::set<std::string> warned;
                        if (warned.insert(bp_id).second)
                            spdlog::warn("CreateUnit: {} has a script but no "
                                         "class named {} — falling back to the "
                                         "base unit class (the script may "
                                         "declare a different name)",
                                         bp_id, explicit_class ? script_class : upper);
                    }
                } else {
                    g_unit_census.import_failed++;
                    g_unit_census.import_failed_bps.insert(bp_id);
                }
                // The result or the error; the function is gone already.
                lua_pop(L, 1); // module table or error string
            } else {
                lua_pop(L, 1); // non-function value of 'import' (leak nit)
            }
        } else {
            g_unit_census.no_script_file++;
            g_unit_census.no_script_bps.insert(bp_id);
        }
    }
    if (!mt_set) {
        lua_pushstring(L, "__unit_class");
        lua_rawget(L, LUA_GLOBALSINDEX);
        if (!lua_istable(L, -1)) {
            lua_pop(L, 1);
            lua_pushstring(L, "moho");
            lua_rawget(L, LUA_GLOBALSINDEX);
            if (lua_istable(L, -1)) {
                lua_pushstring(L, "unit_methods");
                lua_rawget(L, -2);
                lua_remove(L, -2);
            }
        }
        if (lua_istable(L, -1)) {
            lua_setmetatable(L, unit_tbl);
        } else {
            lua_pop(L, 1);
        }
    }

    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, unit_ptr);
    lua_rawset(L, -3);

    // To recognise a handle from an earlier match.
    lua_pushstring(L, "_c_sim_gen");
    lua_pushnumber(L, static_cast<f64>(sim::SimState::sim_generation()));
    lua_rawset(L, -3);

    // The fields that scripts expect.
    osc::lua::set_handle_entity_id(L, -1, id);
    lua_pushstring(L, "Army");
    lua_pushnumber(L, army + 1);
    lua_rawset(L, -3);

    lua_pushstring(L, "VetInstigators");
    lua_newtable(L);
    lua_rawset(L, -3);
    lua_pushstring(L, "VetDamage");
    lua_newtable(L);
    lua_rawset(L, -3);
    lua_pushstring(L, "VetDamageTaken");
    lua_pushnumber(L, 0);
    lua_rawset(L, -3);

    lua_pushstring(L, "Layer");
    lua_pushstring(L, unit_ptr->layer().c_str());
    lua_rawset(L, -3);

    // The scripts read self.UnitId.
    lua_pushstring(L, "UnitId");
    lua_pushstring(L, bp_id);
    lua_rawset(L, -3);

    // The larger side of the footprint. FAF's scripts read it, and older ones set it
    // themselves.
    lua_pushstring(L, "FootPrintSize");
    lua_pushnumber(L, static_cast<double>(std::max(unit_ptr->footprint_size_x(),
                                                   unit_ptr->footprint_size_z())));
    lua_rawset(L, -3);

    lua_pushvalue(L, -1);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    unit_ptr->set_lua_table_ref(ref);

    if (unit_ptr->is_air_unit()) {
        unit_ptr->set_current_altitude(unit_ptr->elevation_target());
        // Over the ground.
        f32 terrain_h = 0;
        if (sim && sim->terrain())
            terrain_h = sim->terrain()->get_terrain_height(unit_ptr->position().x,
                                                           unit_ptr->position().z);
        auto p = unit_ptr->position();
        p.y = terrain_h + unit_ptr->elevation_target();
        unit_ptr->set_position(p);
        unit_ptr->set_orientation(sim::euler_to_quat(0, 0, 0));
    } else if (sim && sim->terrain()) {
        // On the ground, or on the water: the height that a scenario gives is not the ground's.
        auto p = unit_ptr->position();
        const std::string& layer = unit_ptr->layer();
        if (!immobile) unit_ptr->start_on_layer(std::string(layer));
        p.y = (layer == "Seabed" || (immobile && layer == "Land"))
                  ? sim->terrain()->get_terrain_height(p.x, p.z)
              : immobile ? sim->terrain()->get_surface_height(p.x, p.z)
                         : unit_ptr->standing_height(*sim->terrain(), p.x, p.z);
        // Moho::IUnit::CalcSpawnElevation, 0x1012eef0
        if (immobile && (layer == "Sub" || layer == "Air")) p.y += elevation;
        unit_ptr->set_position(p);
    }
    unit_ptr->snap_sim_position(); // it is born where it stands, and has not moved there
    if (immobile || unit_ptr->max_speed() == 0)
        claim_ground_of(L, *sim, *unit_ptr);
    else if (sim->pathfinder() && !unit_ptr->is_air_unit())
        sim->pathfinder()->clusters(unit_ptr->footprint()); // so that they are being built

    spdlog::debug("Created unit {} (entity #{}) at ({}, {}, {})",
                  bp_id, id, x, y, z);
    return id; // Lua table left on stack
}

/// The ground that a building takes (Moho 0x10285763, 0x10286f50): its footprint, or the
/// rectangles of Physics.OccupyRects. A ferry's beacon and an upgrade take none, nor does what
/// has no size: FAF's external factories are made on the deck of their ship and move with it.
static void claim_ground_of(lua_State* L, sim::SimState& sim, const sim::Unit& unit) {
    if (unit.has_category("FERRYBEACON") || unit.has_category("UPGRADE")) return;
    const map::Footprint body = unit.footprint();
    const auto& at = unit.position();
    sim::SimState::GroundClaim claim;
    claim.caps = body.caps;
    auto* store = sim.blueprint_store();
    if (const auto* entry = store ? store->find(unit.blueprint_id()) : nullptr) {
        const int top = lua_gettop(L);
        store->push_lua_table(*entry, L);
        lua_pushstring(L, "Physics");
        lua_gettable(L, -2);
        if (lua_istable(L, -1)) {
            lua_pushstring(L, "OccupyRects");
            lua_gettable(L, -2);
            if (lua_istable(L, -1)) {
                const auto number = [&](int i) {
                    lua_rawgeti(L, -1, i);
                    const f32 v = static_cast<f32>(lua_tonumber(L, -1));
                    lua_pop(L, 1);
                    return v;
                };
                // Middle and half size, from the unit's own middle.
                for (int i = 1; i + 3 <= luaL_getn(L, -1); i += 4) {
                    const f32 x = at.x + number(i), z = at.z + number(i + 1);
                    const f32 half_x = number(i + 2), half_z = number(i + 3);
                    const auto edge = [](f32 v) { return static_cast<i32>(std::floor(v + 0.5f)); };
                    claim.rects.push_back({edge(x - half_x), edge(z - half_z),
                                           edge(x + half_x), edge(z + half_z)});
                }
            }
        }
        lua_settop(L, top);
    }
    if (claim.rects.empty()) {
        if (unit.footprint_size_x() <= 0 || unit.footprint_size_z() <= 0) return;
        claim.rects.push_back(body.rect(body.origin(at.x, at.z)));
    }
    sim.claim_ground(unit.entity_id(), std::move(claim));
}

/// A prop that is worth something takes its footprint if its blueprint says on which layers:
/// rocks, wrecked buses, icebergs; no tree does (Moho 0x102d45d5).
static void claim_ground_of_prop(lua_State* L, sim::SimState& sim, const sim::Entity& prop) {
    auto* store = sim.blueprint_store();
    const auto* entry = store ? store->find(prop.blueprint_id()) : nullptr;
    if (!entry) return;
    const int top = lua_gettop(L);
    store->push_lua_table(*entry, L);
    const int blueprint = lua_gettop(L);
    const auto number = [&](const char* table, const char* field) {
        lua_pushvalue(L, blueprint);
        if (table) {
            lua_pushstring(L, table);
            lua_gettable(L, -2);
        }
        f32 v = 0;
        if (lua_istable(L, -1)) {
            lua_pushstring(L, field);
            lua_gettable(L, -2);
            v = static_cast<f32>(lua_tonumber(L, -1));
        }
        lua_settop(L, blueprint);
        return v;
    };
    map::Footprint body;
    body.caps = static_cast<u8>(number("Footprint", "OccupancyCaps"));
    if (body.caps != 0 && (number("Economy", "ReclaimMassMax") > 0 ||
                           number("Economy", "ReclaimEnergyMax") > 0)) {
        const auto side = [&](const char* name) {
            const f32 own = number("Footprint", name);
            return static_cast<u8>(std::clamp(own > 0 ? own : std::ceil(number(nullptr, name)),
                                              1.f, 255.f));
        };
        body.size_x = side("SizeX");
        body.size_z = side("SizeZ");
        const auto& at = prop.position();
        sim.claim_ground(prop.entity_id(), {{body.rect(body.origin(at.x, at.z))}, body.caps});
    }
    lua_settop(L, top);
}

/// The constructor puts the unit on its layer through Entity::SetCurrentLayer,
/// between OnPreCreate and OnCreate (exe 0x006ac5f5, Moho 0x102853d0), so a script hears
/// OnLayerChange(layer, 'None') first. FAF switches vision and water vision on
/// or off there (lua/sim/Unit.lua, OnLayerChange).
static void dispatch_first_layer(lua_State* L, int tbl, const char* layer) {
    lua_pushstring(L, "OnLayerChange");
    lua_gettable(L, tbl);
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 1);
        return;
    }
    lua_pushvalue(L, tbl);
    lua_pushstring(L, layer);
    lua_pushstring(L, "None");
    if (lua_pcall(L, 3, 0, 0) != 0) {
        spdlog::warn("Unit OnLayerChange error: {}", lua_tostring(L, -1));
        lua_pop(L, 1);
    }
}

/// A factory comes with a first rally point: Economy.InitialRallyX and Z from where it stands,
/// 0 and 5 unless its blueprint says otherwise (exe 0x005a5b01, 0x00526517). Set before the
/// script's OnCreate, and given as any order for what a factory builds, with a number of its
/// own, so that it can be dragged.
static void set_up_initial_rally(lua_State* L, sim::SimState& sim, const sim::Unit& unit) {
    if (!unit.has_category("FACTORY")) return;
    f32 x = 0, z = 5;
    auto* store = osc::lua::LuaState::get_blueprint_store(L);
    const auto* bp = store ? store->find(unit.blueprint_id()) : nullptr;
    const int top = lua_gettop(L);
    if (bp) {
        store->push_lua_table(*bp, L);
        lua_pushstring(L, "Economy");
        lua_rawget(L, -2);
        const auto read = [&](const char* key, f32& value) {
            lua_pushstring(L, key);
            lua_rawget(L, -2);
            if (lua_isnumber(L, -1)) value = static_cast<f32>(lua_tonumber(L, -1));
            lua_pop(L, 1);
        };
        if (lua_istable(L, -1)) {
            read("InitialRallyX", x);
            read("InitialRallyZ", z);
        }
        lua_settop(L, top);
    }
    const auto at = unit.position();
    const auto by = sim::quat_rotate(unit.orientation(), {x, 0, z});
    sim::UnitCommand order;
    order.type = sim::CommandType::Move;
    order.target_pos = {at.x + by.x, at.y + by.y, at.z + by.z};
    sim.give_factory_order({unit.entity_id()}, order, /*clear_existing=*/true);
}

/// What a script hears while its unit is constructed, finished or not, in
/// retail's order (Unit's constructor, SupremeCommander.exe): OnPreCreate
/// (0x006ac2a3), the first layer, every weapon with its own OnCreate
/// (0x006aca40, 0x006db098), and only then the unit's OnCreate (0x006aced4), so
/// that a unit script can use its weapons there. FAF's UAL0001 does.
///
/// `tbl` is the absolute stack index of the unit's Lua table.
static void run_constructor_scripts(lua_State* L, sim::SimState* sim, int tbl, u32 id) {
    const auto unit = [&] { return static_cast<sim::Unit*>(sim->entity_registry().find(id)); };
    const std::string bp_id = unit() ? unit()->blueprint_id() : std::string();

    // __init and __post_init of its class. Commanders name their gun there.
    osc::lua::call_class_initialisers(L, tbl);

    const auto call = [&](const char* method) {
        lua_pushstring(L, method);
        lua_gettable(L, tbl);
        if (!lua_isfunction(L, -1)) {
            lua_pop(L, 1);
            return;
        }
        lua_pushvalue(L, tbl);
        if (lua_pcall(L, 1, 0, 0) != 0) {
            spdlog::warn("Unit {} error ({}): {}", method, bp_id, lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    };
    // The mode it begins in comes before all else, and every unit hears of it, on or off (exe
    // 0x006ac290, 0x006ade30): a silo begins its first missile by itself.
    if (auto* u = unit()) u->switch_auto_mode(u->auto_mode(), L);
    if (const auto* u = unit(); u && u->has_raised_platforms()) sim->note_platforms(id);
    call("OnPreCreate");
    if (auto* u = unit()) dispatch_first_layer(L, tbl, u->layer().c_str());
    if (auto* sim = get_sim(L); sim && sim->terrain())
        if (auto* u = unit()) u->take_terrain_type_of_place(*sim->terrain(), L);
    // CUnitMotion's constructor (0x006bebd6 in SupremeCommander.exe) comes next.
    if (auto* u = unit()) u->hear_depth(L);
    osc::lua::create_unit_weapon_objects(L, unit());
    if (auto* u = unit()) set_up_initial_rally(L, *sim, *u);
    call("OnCreate");
}

/// What comes after the unit exists, for one that is finished from the start: the scripts
/// above, OnStopBeingBuilt, and counting it. `tbl` is its table, by an absolute index. A unit
/// that changes armies is made this way too.
static void finish_complete_unit(lua_State* L, sim::SimState* sim, int tbl,
                                 u32 id, int army) {
    run_constructor_scripts(L, sim, tbl, id);

    // Only for one that is finished.
    auto* unit_ptr = static_cast<sim::Unit*>(sim->entity_registry().find(id));
    if (unit_ptr && !unit_ptr->is_being_built()) {
        lua_pushstring(L, "OnStopBeingBuilt");
        lua_gettable(L, tbl);
        if (lua_isfunction(L, -1)) {
            lua_pushvalue(L, tbl);
            lua_pushnil(L);
            lua_pushstring(L, unit_ptr->layer().c_str());
            if (lua_pcall(L, 3, 0, 0) != 0) {
                spdlog::warn("Unit OnStopBeingBuilt error: {}", lua_tostring(L, -1));
                lua_pop(L, 1);
            }
        } else {
            lua_pop(L, 1);
        }

        // Its neighbours hear of it.
        unit_ptr = static_cast<sim::Unit*>(sim->entity_registry().find(id));
        if (unit_ptr && !unit_ptr->destroyed()) {
            unit_ptr->fire_adjacency_callbacks(sim->entity_registry(), L);
        }
    }

    // Counted after OnStopBeingBuilt, as in retail (Moho 0x10285dbd, 0x10285e37). Looked up
    // again, since a script may have destroyed it.
    {
        auto* u = static_cast<sim::Unit*>(sim->entity_registry().find(id));
        if (u && !u->destroyed() && !u->is_being_built()) {
            if (auto* brain = sim->get_army(army))
                brain->on_unit_created_complete(*u);
        }
    }

    // A finished unit joins the army's pool, where the AI's managers take it from.
    {
        auto* u = static_cast<sim::Unit*>(sim->entity_registry().find(id));
        if (u && !u->destroyed() && !u->is_being_built()) {
            auto* brain = sim->get_army(army);
            if (brain) {
                auto* pool = brain->find_platoon_by_name("ArmyPool");
                if (pool && !pool->has_unit(id)) {
                    pool->add_unit(id);
                }
            }
        }
    }
}

/// CreateUnit(blueprint, army, x, y, z, qx, qy, qz, qw, layer). A rotation of all noughts,
/// which many scripts pass, is replaced by none, with a warning; any other is taken as it is
/// and not normalized (Moho 0x102ac6d7). The layer is a name.
static int l_CreateUnit(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) return luaL_error(L, "CreateUnit: no SimState");

    const char* bp_id = luaL_checkstring(L, 1);

    // An unknown blueprint raises an error, as in retail (exe 0x006d5fe0).
    {
        // Only if there is a store to look in; many tests have none.
        auto* store = sim->blueprint_store();
        if (store && !store->find(bp_id)) {
            spdlog::error("CreateUnit: unknown blueprint id '{}'",
                          bp_id);
            return luaL_error(L, "CreateUnit: there is no unit '%s'", bp_id);
        }
    }

    int army = resolve_army(L, 2, sim);
    if (army < 0 || army >= static_cast<int>(sim->army_count())) {
        spdlog::warn("CreateUnit: invalid army index");
        lua_pushnil(L);
        return 1;
    }

    f32 x = 0, y = 0, z = 0;
    if (lua_gettop(L) >= 5) {
        x = static_cast<f32>(lua_tonumber(L, 3));
        y = static_cast<f32>(lua_tonumber(L, 4));
        z = static_cast<f32>(lua_tonumber(L, 5));
    }

    const char* layer =
        lua_type(L, 10) == LUA_TSTRING ? lua_tostring(L, 10) : nullptr;
    if (!room_for_unit(L, army, bp_id, /*tell=*/true))
        return luaL_error(L, "CreateUnit(%s) failed", bp_id); // (0x006d6535)
    u32 id = create_unit_core(L, bp_id, army, x, y, z, /*being_built=*/false,
                              layer ? sim::layer_to_bit(layer) : 0);
    if (id == 0) { lua_pushnil(L); return 1; }

    int tbl = lua_gettop(L);

    auto* created = static_cast<sim::Unit*>(sim->entity_registry().find(id));

    // Before the scripts run, so that they see the final place and layer.
    if (created && lua_isnumber(L, 6) && lua_isnumber(L, 7) &&
        lua_isnumber(L, 8) && lua_isnumber(L, 9)) {
        sim::Quaternion q;
        q.x = static_cast<f32>(lua_tonumber(L, 6));
        q.y = static_cast<f32>(lua_tonumber(L, 7));
        q.z = static_cast<f32>(lua_tonumber(L, 8));
        q.w = static_cast<f32>(lua_tonumber(L, 9));
        if (q.x == 0.0f && q.y == 0.0f && q.z == 0.0f && q.w == 0.0f) {
            spdlog::warn("CreateUnit {}: a rotation of four zeros, taken for none", bp_id);
            q = sim::Quaternion{};  // identity
        }
        created->set_orientation(q);
    }
    if (created && layer) {
        // One without a motion type has its layer from starting_layer.
        if (!created->motion_type().empty() &&
            created->motion_type() != "RULEUMT_None")
            created->start_on_layer(layer);
        lua_pushstring(L, "Layer");
        lua_pushstring(L, created->layer().c_str());
        lua_rawset(L, tbl);
    }

    finish_complete_unit(L, sim, tbl, id, army);

    return 1; // return Lua table
}

/// For the engine itself: a unit that is only begun. (blueprint, army from 1, x, y, z, the
/// builder's layer, the builder's id) -> entity id, table.
static int l_create_building_unit(lua_State* L) {
    const char* bp_id = luaL_checkstring(L, 1);
    int army = static_cast<int>(lua_tonumber(L, 2)) - 1;
    f32 x = static_cast<f32>(lua_tonumber(L, 3));
    f32 y = static_cast<f32>(lua_tonumber(L, 4));
    f32 z = static_cast<f32>(lua_tonumber(L, 5));

    const u8 layer = lua_type(L, 6) == LUA_TSTRING
                         ? sim::layer_to_bit(lua_tostring(L, 6))
                         : 0;

    u32 id = create_unit_core(L, bp_id, army, x, y, z, /*being_built=*/true,
                              layer);
    if (id == 0) {
        lua_pushnil(L);
        lua_pushnil(L);
        return 2;
    }

    int tbl = lua_gettop(L);

    // Its creator is part of what it is created from, so its scripts find it there.
    if (auto* made = get_sim(L)->entity_registry().find(id))
        static_cast<sim::Unit*>(made)->set_creator_id(static_cast<u32>(lua_tonumber(L, 7)));
    run_constructor_scripts(L, get_sim(L), tbl, id);

    // OnStopBeingBuilt comes when it is finished.

    lua_pushnumber(L, id);
    lua_pushvalue(L, tbl);
    lua_remove(L, tbl);
    return 2;
}

// CreateUnitHPR(blueprint, army, x, y, z, pitch, yaw, roll), in that order.
static int l_CreateUnitHPR(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) return luaL_error(L, "CreateUnitHPR: no SimState");

    const char* bp_id = luaL_checkstring(L, 1);

    // An unknown blueprint raises an error, as in retail (exe 0x006d65f0).
    {
        // Only if there is a store to look in; many tests have none.
        auto* store = sim->blueprint_store();
        if (store && !store->find(bp_id)) {
            spdlog::error("CreateUnitHPR: unknown blueprint id '{}'",
                          bp_id);
            return luaL_error(L, "CreateUnitHPR: there is no unit '%s'", bp_id);
        }
    }

    int army = resolve_army(L, 2, sim);
    if (army < 0 || army >= static_cast<int>(sim->army_count())) {
        spdlog::warn("CreateUnitHPR: invalid army index");
        lua_pushnil(L);
        return 1;
    }

    f32 x = 0, y = 0, z = 0;
    if (lua_gettop(L) >= 5) {
        x = static_cast<f32>(lua_tonumber(L, 3));
        y = static_cast<f32>(lua_tonumber(L, 4));
        z = static_cast<f32>(lua_tonumber(L, 5));
    }
    const f32 pitch = lua_isnumber(L, 6) ? static_cast<f32>(lua_tonumber(L, 6)) : 0;
    const f32 yaw   = lua_isnumber(L, 7) ? static_cast<f32>(lua_tonumber(L, 7)) : 0;
    const f32 roll  = lua_isnumber(L, 8) ? static_cast<f32>(lua_tonumber(L, 8)) : 0;

    if (!room_for_unit(L, army, bp_id, /*tell=*/true))
        return luaL_error(L, "CreateUnitHPR(%s) failed", bp_id); // (0x006d6a34)
    u32 id = create_unit_core(L, bp_id, army, x, y, z, /*being_built=*/false);
    if (id == 0) { lua_pushnil(L); return 1; }

    const int tbl = lua_gettop(L);
    if (pitch != 0.0f || yaw != 0.0f || roll != 0.0f) {
        auto* unit_ptr =
            static_cast<sim::Unit*>(sim->entity_registry().find(id));
        if (unit_ptr)
            unit_ptr->set_orientation(
                sim::euler_to_quat(yaw, pitch, roll));
    }

    finish_complete_unit(L, sim, tbl, id, army);
    return 1; // return Lua table
}

static int l_CreateUnit2(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) return luaL_error(L, "CreateUnit2: no SimState");

    // Copied, because the stack is cleared.
    std::string bp_id_str(luaL_checkstring(L, 1));
    int army = resolve_army(L, 2, sim);
    const std::string layer = lua_type(L, 3) == LUA_TSTRING ? lua_tostring(L, 3) : "";
    f32 x = static_cast<f32>(lua_tonumber(L, 4));
    f32 z = static_cast<f32>(lua_tonumber(L, 5));

    // As the arguments of CreateUnit.
    lua_settop(L, 0);
    lua_pushstring(L, bp_id_str.c_str());
    lua_pushnumber(L, army + 1); // re-encode as 1-based; l_CreateUnit calls resolve_army
    lua_pushnumber(L, x);
    lua_pushnumber(L, 0);
    lua_pushnumber(L, z);
    if (!layer.empty()) {
        for (int i = 0; i < 4; ++i) lua_pushnil(L);
        lua_pushstring(L, layer.c_str());
    }
    return l_CreateUnit(L);
}

static int l_CreateInitialArmyUnit(lua_State* L) {
    // The army comes first here.
    auto* sim = get_sim(L);
    if (!sim) return luaL_error(L, "CreateInitialArmyUnit: no SimState");

    std::string army_str(luaL_checkstring(L, 1));
    std::string bp_id(luaL_checkstring(L, 2));

    i32 army_idx = resolve_army(L, 1, sim);
    auto* brain = sim->get_army(army_idx);
    if (!brain) {
        spdlog::warn("CreateInitialArmyUnit: army '{}' not found", army_str);
        lua_pushnil(L);
        return 1;
    }

    const auto& pos = brain->start_position();
    lua_settop(L, 0);
    lua_pushstring(L, bp_id.c_str());
    lua_pushnumber(L, army_idx + 1); // 1-based for resolve_army
    lua_pushnumber(L, pos.x);
    lua_pushnumber(L, pos.y);
    lua_pushnumber(L, pos.z);
    // What an army begins with its commander's own script gives (GiveInitialResources); the
    // engine gives nothing (exe 0x0070fdc0).
    return l_CreateUnit(L);
}

static int l_ForkThread(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) {
        // Without a simulation: nil.
        lua_pushnil(L);
        return 1;
    }
    return sim->thread_manager().fork_thread(L);
}

static int l_KillThread(lua_State* L) {
    // The coroutine that ForkThread returned.
    if (lua_type(L, 1) == LUA_TTHREAD) {
        if (auto* sim = get_sim(L))
            sim->thread_manager().kill_thread_by_coroutine(lua_tothread(L, 1));
        return 0;
    }
    // Or a table with its number.
    if (lua_istable(L, 1)) {
        lua_pushstring(L, "_c_ref");
        lua_rawget(L, 1);
        if (lua_isnumber(L, -1)) {
            int ref = static_cast<int>(lua_tonumber(L, -1));
            auto* sim = get_sim(L);
            if (sim && ref >= 0) {
                sim->thread_manager().kill_thread(ref);
            }
        }
        lua_pop(L, 1);
    }
    return 0;
}

static int l_GetGameTimeSeconds(lua_State* L) {
    auto* sim = get_sim(L);
    lua_pushnumber(L, sim ? sim->game_time() : 0);
    return 1;
}

/// GetSystemTimeSecondsOnlyForProfileUse(): real time since the program began, not the time of
/// the game (exe 0x00761f60). Every machine gets another number, so nothing in the simulation
/// may be decided by it; the shipped scripts only log it.
static int l_GetSystemTimeSecondsOnlyForProfileUse(lua_State* L) {
    lua_pushnumber(L, osc::core::app_clock_seconds());
    return 1;
}

static int l_GetGameTick(lua_State* L) {
    auto* sim = get_sim(L);
    lua_pushnumber(L, sim ? sim->tick_count() : 0);
    return 1;
}

static int l_SecondsPerTick(lua_State* L) {
    lua_pushnumber(L, sim::SimState::SECONDS_PER_TICK);
    return 1;
}

static int l_ListArmies(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) {
        lua_newtable(L);
        return 1;
    }
    lua_newtable(L);
    for (size_t i = 0; i < sim->army_count(); i++) {
        auto* brain = sim->army_at(i);
        if (brain) {
            lua_pushnumber(L, static_cast<int>(i) + 1);
            lua_pushstring(L, brain->name().c_str());
            lua_settable(L, -3);
        }
    }
    return 1;
}

static int l_GetFocusArmy(lua_State* L) {
    const int stored = osc::lua::focus_army(L);
    lua_pushnumber(L, stored >= 0 ? stored + 1 : -1);
    return 1;
}

static int l_SetFocusArmy(lua_State* L) {
    int army = static_cast<int>(luaL_checknumber(L, 1));
    // Counts from 0, though GetFocusArmy answers from 1: the scripts subtract 1 before they
    // call it. -1 is the observer. See sync_channel.hpp.
    osc::lua::set_focus_army(L, army);
    spdlog::debug("SetFocusArmy: {}", army);
    return 0;
}

static int l_GetArmyBrain(lua_State* L) {
    auto* sim = get_sim(L);
    i32 army_idx = resolve_army(L, 1, sim);
    if (sim) {
        auto* brain = sim->get_army(army_idx);
        if (brain && brain->lua_table_ref() >= 0) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, brain->lua_table_ref());
            return 1;
        }
    }
    // For an army without a brain.
    lua_newtable(L);
    lua_getglobal(L, "moho");
    if (lua_istable(L, -1)) {
        lua_pushstring(L, "aibrain_methods");
        lua_rawget(L, -2);
        if (lua_istable(L, -1)) {
            lua_setmetatable(L, -3);
        } else {
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1); // pop moho
    return 1;
}

static int l_GetEntityById(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) {
        lua_pushnil(L);
        return 1;
    }
    u32 id = static_cast<u32>(luaL_checknumber(L, 1));
    auto* entity = sim->entity_registry().find(id);
    if (!entity || entity->lua_table_ref() < 0) {
        lua_pushnil(L);
        return 1;
    }
    lua_rawgeti(L, LUA_REGISTRYINDEX, entity->lua_table_ref());
    return 1;
}

static int l_Warp(lua_State* L) {
    // Warp(entity, position[, orientation])
    auto* sim = get_sim(L);
    if (!sim) return 0;

    if (!lua_istable(L, 1)) return 0;
    auto* entity = check_entity(L, 1);
    if (!entity) return 0;

    if (lua_istable(L, 2)) {
        sim::Vector3 v;
        lua_rawgeti(L, 2, 1);
        v.x = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        lua_rawgeti(L, 2, 2);
        v.y = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        lua_rawgeti(L, 2, 3);
        v.z = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        entity->set_position(v);
    }

    if (lua_istable(L, 3)) {
        sim::Quaternion q;
        lua_rawgeti(L, 3, 1);
        q.x = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        lua_rawgeti(L, 3, 2);
        q.y = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        lua_rawgeti(L, 3, 3);
        q.z = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        lua_rawgeti(L, 3, 4);
        q.w = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        entity->set_orientation(q);
    }
    if (entity->is_unit() && sim->terrain()) {
        auto* unit = static_cast<sim::Unit*>(entity);
        if (unit->max_speed() > 0 && unit->transport_id() == 0)
            unit->put_by_script(*sim->terrain(), L);
    }
    // After both are set, so that nothing is drawn between.
    entity->snap_sim_position();
    entity->snap_presentation_transform();
    entity->note_warp();
    if (entity->is_unit())
        static_cast<sim::Unit*>(entity)->navigator().note_placed();
    return 0;
}

static int l_IsDestroyed(lua_State* L) {
    if (!lua_istable(L, 1)) {
        lua_pushboolean(L, 1);
        return 1;
    }
    // Each kind of handle is looked up in its own way; a weapon's points to no entity.
    auto has = [L](const char* key) {
        lua_pushstring(L, key);
        lua_rawget(L, 1);
        const bool present = !lua_isnil(L, -1);
        lua_pop(L, 1);
        return present;
    };
    lua_pushstring(L, "_c_object");
    lua_rawget(L, 1);
    const void* object = lua_touserdata(L, -1);
    lua_pop(L, 1);

    bool alive = false;
    if (has("_c_unit")) {
        const auto* owner = check_owner_unit(L, 1);
        alive = owner && object &&
                (check_weapon(L, 1) || check_navigator(L, 1) ||
                 check_manipulator(L, 1));
    } else if (has("_c_platoon_id")) {
        alive = check_platoon(L, 1) != nullptr;
    } else if (has("_c_id")) {
        lua_pushstring(L, "_c_id");
        lua_rawget(L, 1);
        lua_pushstring(L, "_c_sim_gen");
        lua_rawget(L, 1);
        const auto id = static_cast<u32>(lua_tonumber(L, -2));
        const bool current = lua_isnumber(L, -1) &&
            lua_tonumber(L, -1) == sim::SimState::sim_generation();
        lua_pop(L, 2);
        auto* state = get_sim(L);
        alive = object && state && current &&
                state->effect_registry().find(id) == object;
    } else if (check_entity(L, 1)) {
        alive = true;
    } else {
        alive = check_brain(L, 1) != nullptr ||
                (object && sim::Waitable::is_live(
                               Side::Match, static_cast<const sim::Waitable*>(object)));
    }
    lua_pushboolean(L, !alive);
    return 1;
}

static int l_IsUnit(lua_State* L) {
    if (!lua_istable(L, 1)) { lua_pushboolean(L, 0); return 1; }
    auto* e = check_entity(L, 1);
    lua_pushboolean(L, e && e->is_unit() ? 1 : 0);
    return 1;
}

/// IsProp(entity) -> boolean
static int l_IsProp(lua_State* L) {
    if (!lua_istable(L, 1)) { lua_pushboolean(L, 0); return 1; }
    auto* e = check_entity(L, 1);
    lua_pushboolean(L, e && e->is_prop() ? 1 : 0);
    return 1;
}

/// IsProjectile(entity) -> boolean
static int l_IsProjectile(lua_State* L) {
    if (!lua_istable(L, 1)) { lua_pushboolean(L, 0); return 1; }
    auto* e = check_entity(L, 1);
    lua_pushboolean(L, e && e->is_projectile() ? 1 : 0);
    return 1;
}

/// IsCollisionBeam(entity) -> boolean. By a flag, since a beam has no class of its own here.
static int l_IsCollisionBeam(lua_State* L) {
    if (!lua_istable(L, 1)) { lua_pushboolean(L, 0); return 1; }
    auto* e = check_entity(L, 1);
    lua_pushboolean(L, e && e->is_collision_beam() ? 1 : 0);
    return 1;
}

static int l_IsEntity(lua_State* L) {
    if (!lua_istable(L, 1)) { lua_pushboolean(L, 0); return 1; }
    lua_pushboolean(L, check_entity(L, 1) != nullptr);
    return 1;
}

// ArmyGetHandicap(army) -> handicap fraction (0..1)
static int l_ArmyGetHandicap(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) { lua_pushnumber(L, 0); return 1; }
    i32 idx = resolve_army(L, 1, sim);
    if (idx < 0 || static_cast<size_t>(idx) >= sim->army_count()) { lua_pushnumber(L, 0); return 1; }
    auto* brain = sim->get_army(idx);
    lua_pushnumber(L, brain ? brain->handicap() : 0.0);
    return 1;
}

static int l_GetTerrainHeight(lua_State* L) {
    auto* sim = get_sim(L);
    f32 x = static_cast<f32>(luaL_checknumber(L, 1));
    f32 z = static_cast<f32>(luaL_checknumber(L, 2));
    if (sim && sim->terrain()) {
        lua_pushnumber(L, sim->terrain()->get_terrain_height(x, z));
    } else {
        lua_pushnumber(L, 0);
    }
    return 1;
}

static int l_GetSurfaceHeight(lua_State* L) {
    auto* sim = get_sim(L);
    f32 x = static_cast<f32>(luaL_checknumber(L, 1));
    f32 z = static_cast<f32>(luaL_checknumber(L, 2));
    if (sim && sim->terrain()) {
        lua_pushnumber(L, sim->terrain()->get_surface_height(x, z));
    } else {
        lua_pushnumber(L, 0);
    }
    return 1;
}

// -- Types of ground --
// The map has a code for each ogrid, and /lua/TerrainTypes.lua a table for each code (exe
// 0x0057ea30, 0x007603a0, 0x00760420). Scripts get the game's own table and nothing that we
// add.

using sim::kTerrainTypesKey;
using sim::push_terrain_type;

/// Outside the map the code is 1, 'Default' (exe 0x007603cc), which scripts ask for with
/// GetTerrainType(-1, -1).
static i32 terrain_type_code(lua_State* L, f32 x, f32 z) {
    auto* sim = get_sim(L);
    if (sim && sim->terrain()) {
        const i32 code = sim->terrain()->terrain_type_code_at(x, z);
        if (code >= 0) return code;
    }
    return 1;
}

static int l_GetTerrainType(lua_State* L) {
    f32 x = static_cast<f32>(luaL_checknumber(L, 1));
    f32 z = static_cast<f32>(luaL_checknumber(L, 2));
    push_terrain_type(L, terrain_type_code(L, x, z));
    return 1;
}

int load_terrain_types(LuaState& state, const vfs::VirtualFileSystem& vfs,
                       std::array<bool, 256>* blocking_out) {
    lua_State* L = state.raw();

    // Nothing blocks until the table says so.
    if (blocking_out) blocking_out->fill(false);

    // Also when loading fails, so that nobody reads an old table.
    lua_pushstring(L, kTerrainTypesKey);
    lua_newtable(L);
    lua_rawset(L, LUA_REGISTRYINDEX);

    auto data = vfs.read_file("/lua/TerrainTypes.lua");
    if (!data) {
        spdlog::warn("no terrain types: there is no /lua/TerrainTypes.lua");
        return 0;
    }

    if (luaL_loadbuffer(L, data->data(), data->size(),
                        "@/lua/TerrainTypes.lua") != 0) {
        spdlog::warn("TerrainTypes.lua compile error: {}",
                     lua_tostring(L, -1) ? lua_tostring(L, -1) : "?");
        lua_pop(L, 1);
        return 0;
    }

    // In an environment of its own: nobody else reads its globals.
    lua_newtable(L);              // env
    lua_newtable(L);              // metatable
    lua_pushstring(L, "__index");
    lua_pushvalue(L, LUA_GLOBALSINDEX);
    lua_rawset(L, -3);
    lua_setmetatable(L, -2);
    lua_pushvalue(L, -1);         // keep a copy of env below the chunk
    lua_setfenv(L, -3);

    lua_insert(L, -2);            // env, chunk
    if (lua_pcall(L, 0, 0, 0) != 0) {
        spdlog::warn("TerrainTypes.lua error: {}",
                     lua_tostring(L, -1) ? lua_tostring(L, -1) : "?");
        lua_pop(L, 2);            // error, env
        return 0;
    }

    lua_pushstring(L, "TerrainTypes");
    lua_rawget(L, -2);
    if (!lua_istable(L, -1)) {
        spdlog::warn("no terrain types: /lua/TerrainTypes.lua has no table of them");
        lua_pop(L, 2);
        return 0;
    }

    lua_pushstring(L, kTerrainTypesKey);
    lua_rawget(L, LUA_REGISTRYINDEX);   // slots

    int registered = 0;
    const int n = luaL_getn(L, -2);
    for (int i = 1; i <= n; i++) {
        lua_rawgeti(L, -2, i);          // entry
        if (!lua_istable(L, -1)) { lua_pop(L, 1); continue; }
        lua_pushstring(L, "TypeCode");
        lua_rawget(L, -2);
        if (lua_isnumber(L, -1)) {
            // One byte, as the map has it.
            const int code = static_cast<int>(lua_tonumber(L, -1)) & 0xFF;
            lua_pop(L, 1);              // TypeCode
            if (blocking_out) {
                // A missing field does not block.
                lua_pushstring(L, "Blocking");
                lua_rawget(L, -2);
                (*blocking_out)[static_cast<size_t>(code)] =
                    lua_toboolean(L, -1) != 0;
                lua_pop(L, 1);          // Blocking
            }
            lua_rawseti(L, -2, code);   // slots[code] = entry
            registered++;
        } else {
            lua_pop(L, 2);              // TypeCode, entry
        }
    }

    lua_pop(L, 3);                      // slots, TerrainTypes, env
    spdlog::info("  Loaded terrain types: {} codes from /lua/TerrainTypes.lua",
                 registered);
    return registered;
}

// ====================================================================
// Categories system
// ====================================================================

// The object itself is made in lua/category_utils.cpp, for all states.

// `categories.X` makes the category X when it is first asked for.
static int categories_index(lua_State* L) {
    const char* name = lua_tostring(L, 2);
    if (!name) {
        lua_pushnil(L);
        return 1;
    }

    osc::lua::push_category_name(L, name);

    lua_pushvalue(L, 2); // key
    lua_pushvalue(L, -2); // value
    lua_rawset(L, 1); // categories[key] = value

    return 1;
}

static void setup_categories(lua_State* L) {
    osc::lua::install_category_metatable(L);

    lua_newtable(L); // categories table

    lua_newtable(L); // metatable
    lua_pushstring(L, "__index");
    lua_pushcfunction(L, categories_index);
    lua_rawset(L, -3);
    lua_setmetatable(L, -2);

    lua_setglobal(L, "categories");
}

void setup_categories_global(lua_State* L) {
    setup_categories(L);
}

static void push_vec3(lua_State* L, f32 x, f32 y, f32 z);
static void read_vec3(lua_State* L, int idx, f32& x, f32& y, f32& z);

/// What OnDamage is told of where a hit came from: the way from there to the
/// middle of what was hit (exe 0x0073f8fe; for areas 0x0073e782, 0x0073e301). A
/// shield draws the hit there: as far out as it is long, and turned against it.
static Vector3 way_from(const Vector3& origin, const sim::Entity& target) {
    const auto& at = target.position();
    return {at.x - origin.x, at.y - origin.y, at.z - origin.z};
}

// Damage(instigator, location, target, amount, damageType). The location comes second; the
// function list leaves it out.
static int l_Damage(lua_State* L) {
    if (!lua_istable(L, 3)) return 0; // target must be a table

    f32 amount = static_cast<f32>(lua_tonumber(L, 4));
    if (amount <= 0) return 0;

    // Nobody is damaged by its own shot here. An ally can be.
    if (lua_istable(L, 1) && lua_rawequal(L, 1, 3)) return 0;

    const int dtype_idx = 5;

    auto* sim = get_sim(L);
    auto* target_e = check_entity(L, 3);
    if (target_e && target_e->is_killed()) return 0; // the dead take none (0x0073e8e0)
    if (target_e && target_e->is_unit() && sim) {
        auto* target_unit = static_cast<sim::Unit*>(target_e);
        // Whether it can be damaged at all its script asks, in OnDamage.
        const char* dtype = (dtype_idx > 0 && lua_type(L, dtype_idx) == LUA_TSTRING)
                            ? lua_tostring(L, dtype_idx) : "Normal";
        amount *= target_unit->armor_multiplier(
            dtype, sim->armor_definition().get_multiplier(
                       target_unit->armor_type(), dtype));
        if (amount <= 0) return 0;
        u32 instigator_id = 0;
        if (lua_istable(L, 1)) {
            auto* instigator = check_entity(L, 1);
            if (instigator) {
                target_unit->set_last_attacker_id(instigator->entity_id());
                instigator_id = instigator->entity_id();
            }
        }
        if (instigator_id > 0) {
            target_unit->record_damage(instigator_id, amount);
            // For the statistics of hits: damage by a projectile is a hit.
            if (sim::AaStats::instance().enabled())
                sim::AaStats::instance().record_damage_credit(instigator_id);
        }
    }

    if (target_e && sim && sim::CombatTally::on())
        sim::CombatTally::instance().arrived(*sim, check_entity(L, 1), *target_e, amount);

    lua_pushstring(L, "OnDamage");
    lua_gettable(L, 3); // target["OnDamage"]
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 1);
        // Something without an OnDamage just loses health.
        if (target_e) {
            target_e->adjust_health(-amount, L);
        }
        return 0;
    }

    // target:OnDamage(instigator, amount, vector, damageType)
    lua_pushvalue(L, 3); // self (target)
    lua_pushvalue(L, 1); // instigator
    lua_pushnumber(L, amount);
    if (target_e) {
        Vector3 origin;
        read_vec3(L, 2, origin.x, origin.y, origin.z);
        const Vector3 way = way_from(origin, *target_e);
        push_vec3(L, way.x, way.y, way.z);
    } else {
        lua_pushvalue(L, 2); // not an entity: a test's stand-in
    }
    lua_pushvalue(L, dtype_idx); // damageType
    if (lua_pcall(L, 5, 0, 0) != 0) {
        // With the blueprint, because the script's line says nothing about whose it was.
        spdlog::warn("OnDamage error on {} #{}: {}",
                     target_e ? target_e->blueprint_id() : std::string("?"),
                     target_e ? target_e->entity_id() : 0u,
                     lua_tostring(L, -1));
        lua_pop(L, 1);
    }
    return 0;
}

// The first and third number of a position.
static void extract_position_xz(lua_State* L, int idx, f32& x, f32& z) {
    if (!lua_istable(L, idx)) return;
    lua_pushnumber(L, 1);
    lua_gettable(L, idx);
    x = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    lua_pushnumber(L, 3);
    lua_gettable(L, idx);
    z = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 1);
}

// True unless there was an error. `impact` is OnDamage's third argument, see way_from.
static bool call_ondamage(lua_State* L, int target_ref,
                          int instigator_idx, f32 amount,
                          int damageType_idx,
                          const Vector3& impact) {
    lua_rawgeti(L, LUA_REGISTRYINDEX, target_ref);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return false;
    }

    auto* e = check_entity(L, -1);
    if (e && e->is_unit()) {
        auto* sim = get_sim(L);
        const char* dtype = (damageType_idx > 0 && lua_type(L, damageType_idx) == LUA_TSTRING)
                            ? lua_tostring(L, damageType_idx) : "Normal";
        auto* u = static_cast<sim::Unit*>(e);
        if (sim) {
            amount *= u->armor_multiplier(
                dtype, sim->armor_definition().get_multiplier(
                           u->armor_type(), dtype));
        }
    }
    if (amount <= 0) { lua_pop(L, 1); return true; }
    if (auto* sim = e && sim::CombatTally::on() ? get_sim(L) : nullptr)
        sim::CombatTally::instance().arrived(
            *sim, instigator_idx > 0 ? check_entity(L, instigator_idx) : nullptr, *e, amount);

    lua_pushstring(L, "OnDamage");
    lua_gettable(L, -2);
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 2); // pop non-function + target table
        return true;    // no handler is not an error
    }

    lua_pushvalue(L, -2);            // self (target)
    if (instigator_idx > 0)
        lua_pushvalue(L, instigator_idx);
    else
        lua_pushnil(L);              // no instigator
    lua_pushnumber(L, amount);
    push_vec3(L, impact.x, impact.y, impact.z);
    if (damageType_idx > 0)
        lua_pushvalue(L, damageType_idx);
    else
        lua_pushnil(L);
    if (lua_pcall(L, 5, 0, 0) != 0) {
        // With the blueprint, because the script's line says nothing about whose it was.
        spdlog::warn("OnDamage error on {} #{}: {}",
                     e ? e->blueprint_id() : std::string("?"),
                     e ? e->entity_id() : 0u, lua_tostring(L, -1));
        lua_pop(L, 1);
    }

    lua_pop(L, 1); // pop target table
    return true;
}

// No filter for what is under water: MohoEngine.dll has one, but neither program does (exe
// 0x0073e100, FAF 0x00737680).

/// NOSPLASHDAMAGE: neither areas nor rings.
static bool immune_to_splash(const sim::Entity& e) {
    return e.is_unit() &&
           static_cast<const sim::Unit&>(e).has_category("NOSPLASHDAMAGE");
}

// Which shields take part, and how much of the damage each absorbs for those below it (FAF
// 0x00736eb0, 0x00736e40). By their ids, because scripts may remove one meanwhile.
struct DomeCover {
    u32 shield_id;
    f32 absorbed;
};

static void shield_prepass(lua_State* L, sim::SimState* sim, int instigator_idx,
                          f32 px, f32 py, f32 pz, f32 radius, f32 amount,
                          int dtype_idx, bool damage_friendly, i32 instigator_army,
                          std::vector<DomeCover>& covered) {
    // All shields that it can touch, wherever their origin is. A little more than that, for the
    // rounding: each is looked at below.
    const f32 reach = radius + 1.0f;
    for (u32 eid : sim->entity_registry().collect_shields_in_rect(px - reach, pz - reach,
                                                                  px + reach, pz + reach)) {
        auto* e = sim->entity_registry().find(eid);
        if (!e || !e->is_shield()) continue;
        auto* s = static_cast<sim::Shield*>(e);
        if (!sim::entity_has_collision_volume(*s)) continue;
        if (s->lua_table_ref() < 0) continue;
        // From the shield to the instigator; for victims it is the other way round.
        if (!damage_friendly && instigator_army >= 0 &&
            sim->is_ally(s->army(), instigator_army)) continue;

        const Vector3 origin{px, py, pz};
        if (s->collision_shape().type == sim::CollisionShapeType::SPHERE) {
            const auto sphere = sim::entity_collision_bounds(*s);
            const f32 dx = px-sphere.centre.x, dy = py-sphere.centre.y,
                      dz = pz-sphere.centre.z;
            // An explosion inside a dome does not meet it (FAF 0x00736f9b).
            if (std::sqrt(dx*dx+dy*dy+dz*dz) <= sphere.half.x-.1f) continue;
        }
        // By the exact shape, without the shortcut for large radii. For a ring the outer radius
        // decides.
        if (!sim::sphere_hits_entity(origin, radius, *s)) continue;

        lua_rawgeti(L, LUA_REGISTRYINDEX, s->lua_table_ref());
        if (!lua_istable(L, -1)) { lua_pop(L, 1); continue; }
        const int stbl = lua_gettop(L);
        lua_pushstring(L, "OnGetDamageAbsorption");
        lua_gettable(L, stbl);
        f32 absorbed = 0;
        if (lua_isfunction(L, -1)) {
            lua_pushvalue(L, stbl);
            if (instigator_idx > 0) lua_pushvalue(L, instigator_idx);
            else lua_pushnil(L);
            lua_pushnumber(L, amount);
            if (dtype_idx > 0) lua_pushvalue(L, dtype_idx);
            else lua_pushstring(L, "Normal");
            if (lua_pcall(L, 4, 1, 0) != 0) {
                spdlog::warn("OnGetDamageAbsorption error: {}",
                             lua_tostring(L, -1));
                lua_pop(L, 1);
            } else {
                absorbed = static_cast<f32>(lua_tonumber(L, -1));
                lua_pop(L, 1);
            }
        } else {
            lua_pop(L, 1);
        }
        lua_pop(L, 1); // shield table

        if (absorbed <= 0) continue;
        covered.push_back({eid, absorbed});
    }
}

static f32 damage_after_shields(const sim::EntityRegistry& registry,
                               const sim::Entity& victim, f32 amount,
                               const std::vector<DomeCover>& covered) {
    for (const auto& c : covered) {
        const auto* shield = registry.find(c.shield_id);
        if (shield &&
            sim::point_inside_entity(victim.position(), *shield))
            amount -= c.absorbed;
    }
    return amount;
}

// MetaImpact(instigator, location, radius, amount, category, [damageFriendly]) pushes units and
// does no damage (Moho 0x10308ab0). Sideways (1 - dist/radius * 0.25) * amount, upwards (radius
// - dist) * amount. What is under a shield is spared. Vanilla uses it.
static int l_MetaImpact(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) return 0;

    f32 px = 0, pz = 0;
    extract_position_xz(L, 2, px, pz);
    f32 py = 0;
    if (lua_istable(L, 2)) {
        lua_pushnumber(L, 2);
        lua_gettable(L, 2);
        py = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
    }
    const f32 radius = static_cast<f32>(lua_tonumber(L, 3));
    const f32 amount = static_cast<f32>(lua_tonumber(L, 4));
    if (radius <= 0 || amount == 0) return 0;

    auto* instigator = check_entity(L, 1);
    const i32 instigator_army = instigator ? instigator->army() : -1;
    // False if it is not given.
    const bool affect_friendly =
        lua_isboolean(L, 6) ? (lua_toboolean(L, 6) != 0) : false;
    const bool has_category = osc::lua::is_category(L, 5);

    std::vector<const sim::Shield*> domes;
    for (u32 eid : sim->entity_registry().collect_in_radius(px, pz, radius + 64.0f)) {
        auto* e = sim->entity_registry().find(eid);
        if (!e || !e->is_shield()) continue;
        auto* sh = static_cast<sim::Shield*>(e);
        if (sh->is_on && sh->health() > 0) domes.push_back(sh);
    }
    auto under_dome = [&](const sim::Entity& e) {
        for (const auto* sh : domes) {
            const f32 dx = e.position().x - sh->position().x;
            const f32 dy = e.position().y - sh->position().y;
            const f32 dz = e.position().z - sh->position().z;
            const f32 r = sh->radius();
            if (dx * dx + dy * dy + dz * dz <= r * r) return true;
        }
        return false;
    };

    for (u32 eid : sim->entity_registry().collect_in_radius(
             px, pz, radius, sim::EntityRegistry::Among::Units)) {
        auto* e = sim->entity_registry().find(eid);
        if (!e || e->is_killed() || !e->is_unit()) continue; // 0x0073e950
        auto* u = static_cast<sim::Unit*>(e);
        if (!affect_friendly && instigator_army >= 0 &&
            u->army() == instigator_army)
            continue;
        if (has_category &&
            !osc::lua::unit_matches_category(L, 5, u->categories()))
            continue;
        if (under_dome(*u)) continue;

        const f32 dx = u->position().x - px;
        const f32 dy = u->position().y - py;
        const f32 dz = u->position().z - pz;
        const f32 dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (dist > radius) continue;

        // Straight up for a unit that stands right there.
        const f32 flat = std::sqrt(dx * dx + dz * dz);
        const f32 h_mag = (1.0f - (dist / radius) * 0.25f) * amount;
        const f32 v_mag = (radius - dist) * amount;
        if (flat > 1e-4f) {
            u->add_impulse(dx / flat * h_mag, dz / flat * h_mag,
                           u->max_speed());
        }
        auto vel = u->velocity();
        vel.y += v_mag;
        u->set_velocity(vel);
    }
    return 0;
}

// DamageArea(instigator, position, radius, amount, damageType, damageFriendly, damageSelf)
static int l_DamageArea(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) return 0;

    f32 px = 0, pz = 0;
    extract_position_xz(L, 2, px, pz);
    f32 radius = static_cast<f32>(lua_tonumber(L, 3));
    f32 amount = static_cast<f32>(lua_tonumber(L, 4));
    if (amount <= 0 || radius <= 0) return 0;

    // By the bounds of each body, so that large ones count wherever their origin is.
    auto targets = sim->entity_registry().collect_collision_in_rect(
        px-radius, pz-radius, px+radius, pz+radius, /*with_going=*/true);

    auto* instigator = check_entity(L, 1);
    i32 instigator_army = instigator ? instigator->army() : -1;
    bool damage_friendly = lua_toboolean(L, 6) != 0;
    bool damage_self = lua_isboolean(L, 7) ? (lua_toboolean(L, 7) != 0) : false;

    // Shields first: what they absorb does not reach those below.
    f32 py = 0;
    {
        lua_pushnumber(L, 2);
        lua_gettable(L, 2);
        py = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
    }
    std::vector<DomeCover> covered;
    shield_prepass(L, sim, 1, px, py, pz, radius, amount, 5,
                   damage_friendly, instigator_army, covered);

    for (u32 eid : targets) {
        auto* target = sim->entity_registry().find(eid);
        // One that was destroyed this tick hears of it too, and its script asks (Moho
        // 0x10308240).
        if (!target) continue;
        // The shields have their turn after the others.
        if (target->is_shield()) continue;
        // Without a body there is nothing to hit. Otherwise a nuke's own invisible controller,
        // which stands in the middle, would be destroyed by its first ring.
        if (!sim::entity_has_collision_volume(*target)) continue;
        // A radius above 3 counts a little more, as in retail; DamageRing does not.
        if (!sim::area_query_hits_entity({px, py, pz}, radius, *target))
            continue;
        int ref = target->lua_table_ref();
        if (ref < 0) continue;
        // Whether it can be damaged at all its script asks, in OnDamage.

        if (!damage_friendly && instigator_army >= 0 &&
            sim->is_ally(instigator_army, target->army()))
            continue;

        if (!damage_self && instigator && target == instigator) continue;

        if (immune_to_splash(*target)) continue;

        const f32 dealt = damage_after_shields(sim->entity_registry(), *target, amount, covered);
        if (dealt <= 0) continue;
        {
            call_ondamage(L, ref, 1, dealt, 5, way_from({px, py, pz}, *target));
            // For the statistics: flak hits in no other way.
            if (instigator && sim::AaStats::instance().enabled())
                sim::AaStats::instance().record_damage_credit(
                    instigator->entity_id());
        }
    }
    // Now the shields, with what they have absorbed (FAF 0x00737965). What becomes of one is up
    // to its script.
    for (const auto& c : covered) {
        auto* shield = sim->entity_registry().find(c.shield_id);
        if (!shield || shield->lua_table_ref() < 0) continue;
        call_ondamage(L, shield->lua_table_ref(), 1, c.absorbed, 5, way_from({px, py, pz}, *shield));
    }
    return 0;
}

static int l_DamageRing(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) return 0;

    f32 px = 0, pz = 0;
    extract_position_xz(L, 2, px, pz);
    f32 inner_radius = static_cast<f32>(lua_tonumber(L, 3));
    f32 outer_radius = static_cast<f32>(lua_tonumber(L, 4));
    f32 amount = static_cast<f32>(lua_tonumber(L, 5));
    // Not without an inner radius, as in retail: a nuke's inner ring would strike everything
    // twice.
    if (amount <= 0 || outer_radius <= 0) return 0;
    if (inner_radius <= 0 || inner_radius >= outer_radius) {
        spdlog::warn("DamageRing: degenerate annulus min={} max={} — rejected",
                     inner_radius, outer_radius);
        return 0;
    }

    // As in DamageArea.
    auto targets = sim->entity_registry().collect_collision_in_rect(
        px-outer_radius, pz-outer_radius, px+outer_radius, pz+outer_radius, /*with_going=*/true);

    auto* instigator = check_entity(L, 1);
    i32 instigator_army = instigator ? instigator->army() : -1;
    bool damage_friendly = lua_toboolean(L, 7) != 0;
    bool damage_self =
        lua_isboolean(L, 8) ? (lua_toboolean(L, 8) != 0) : false;

    // Shields absorb a ring but are not damaged by it, unlike in DamageArea. That is retail's.
    f32 py = 0;
    {
        lua_pushnumber(L, 2);
        lua_gettable(L, 2);
        py = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
    }
    std::vector<DomeCover> covered;
    shield_prepass(L, sim, 1, px, py, pz, outer_radius, amount, 6,
                   damage_friendly, instigator_army, covered);

    for (u32 eid : targets) {
        auto* target = sim->entity_registry().find(eid);
        if (!target) continue;
        if (target->is_shield()) continue;
        // Without a body there is nothing to hit, as in DamageArea.
        if (!sim::entity_has_collision_volume(*target)) continue;
        int ref = target->lua_table_ref();
        if (ref < 0) continue;
        // Whether it can be damaged at all its script asks, in OnDamage.

        // By the body and not by its middle: it must not touch the inner circle and has to
        // touch the outer one.
        {
            const sim::Vector3 at{px, py, pz};
            if (sim::sphere_hits_entity(at, inner_radius, *target))
                continue;  // intersects the hole
            if (!sim::sphere_hits_entity(at, outer_radius, *target))
                continue;  // beyond the outer edge
        }

        if (!damage_friendly && instigator_army >= 0 &&
            sim->is_ally(instigator_army, target->army()))
            continue;
        if (!damage_self && instigator && target == instigator) continue;

        if (immune_to_splash(*target)) continue;
        const f32 dealt = damage_after_shields(sim->entity_registry(), *target, amount, covered);
        if (dealt <= 0) continue;
        {
            call_ondamage(L, ref, 1, dealt, 6, way_from({px, py, pz}, *target));
        }
    }
    return 0;
}

// From lua_stubs.hpp, which is included at the top: here it would end up in this namespace.
static int (*const stub_noop)(lua_State*) = lua_stubs::noop;

// An object whose methods all do nothing and return it, so that calls can be chained.
static int dummy_method(lua_State* L) {
    lua_pushvalue(L, 1);
    return 1;
}
static int dummy_index(lua_State* L) {
    lua_pushcfunction(L, dummy_method);
    return 1;
}
static int stub_dummy_object(lua_State* L) {
    lua_newtable(L); // the dummy object

    // One metatable for all of them.
    lua_pushstring(L, "__dummy_object_mt");
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L); // metatable

        lua_pushstring(L, "__index");
        lua_pushcfunction(L, dummy_index);
        lua_rawset(L, -3);

        lua_pushstring(L, "__dummy_object_mt");
        lua_pushvalue(L, -2);
        lua_rawset(L, LUA_REGISTRYINDEX);
    }
    lua_setmetatable(L, -2);
    return 1;
}

/// The bone argument of all functions for effects (exe 0x00699010). A number is taken as it is,
/// with a warning outside of -2 up to the number of bones. A name is looked up, and an unknown
/// one is -1 with a warning; nil is -1. -1 is the middle of the entity and -2 its origin.
static i32 effect_opt_bone(const sim::Entity* e, lua_State* L, int arg) {
    const auto* bd = e ? e->bone_data() : nullptr;
    const int t = lua_type(L, arg);

    if (t == LUA_TNUMBER) {
        const i32 idx = static_cast<i32>(lua_tonumber(L, arg));
        // Retail warns and uses the number all the same.
        if (bd && (idx < -2 || idx >= bd->bone_count()))
            spdlog::debug("effect bone: invalid bone index of {}; must be "
                          "between -2 (inclusive) and {} (exclusive)",
                          idx, bd->bone_count());
        return idx;
    }

    if (t == LUA_TSTRING) {
        const char* name = lua_tostring(L, arg);
        if (bd) {
            const i32 idx = bd->find_bone(name);
            if (idx >= 0) return idx;
        }
        // Each name once, because these functions are called thousands of times.
        static std::set<std::string> warned;
        if (name && warned.insert(name).second)
            spdlog::warn("effect bone: invalid bone name \"{}\" — effect falls "
                         "back to the entity origin",
                         name);
        return -1;
    }

    return -1; // nil, and anything else, is the entity origin
}

/// With the metatable of moho.IEffect.
static void push_ieffect_table(lua_State* L, sim::IEffect* fx) {
    if (fx) {
        if (auto* state = get_sim(L))
            state->beam_trace().created(*fx, state->entity_registry(),
                                        state->tick_count(), L);
    }
    lua_newtable(L); // the effect table
    int fx_tbl = lua_gettop(L);

    // The address, for speed. It has to be checked by _c_id before use, because effects are
    // freed while scripts keep their tables.
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, fx);
    lua_rawset(L, fx_tbl);

    lua_pushstring(L, "_c_id");
    lua_pushnumber(L, fx ? fx->id() : 0);
    lua_rawset(L, fx_tbl);
    lua_pushstring(L, "_c_sim_gen");
    lua_pushnumber(L, sim::SimState::sim_generation());
    lua_rawset(L, fx_tbl);

    osc::lua::set_instance_metatable(L, fx_tbl, "IEffect", nullptr);
    // The effect holds its table for as long as it lives, as in retail (exe 0x0077ff10). FAF's
    // trash bags are weak, so a table that nobody holds would drop out of them.
    if (fx) {
        lua_pushvalue(L, fx_tbl);
        fx->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
    }
}

// When the emitter ends by itself, from its blueprint. Nothing else would end it: the scripts
// do not keep the handle of a muzzle flash. A negative lifetime is endless. Not for beams,
// which the scripts end themselves.
static void stamp_emitter_lifetime(sim::SimState* sim, sim::IEffect* fx,
                                   const char* bp, lua_State* L) {
    if (!sim || !fx || !bp || !*bp) return;
    const auto* data = osc::renderer::shared_emitter_blueprints().get(bp, L);
    if (!data) return;
    // Always, because a script may give it a LIFETIME later.
    fx->set_birth_time(sim->game_time());
    const f32 seconds = osc::renderer::emitter_lifetime_seconds(*data);
    if (seconds < 0.0f) return;  // Lifetime < 0: runs until destroyed
    fx->set_param("LIFETIME", seconds);
}

/// Whether a script may have this emitter. The engine makes none from a name it
/// has no blueprint for: it says so (Moho 0x10243bb1, 0x102576a1) and the call
/// returns nothing at all (EXE 0x00676e6f, 0x006762ee, 0x0067791f, 0x0067704f).
/// An effect without a blueprint has no lifetime either and stayed for as long
/// as its unit did.
static bool has_emitter_blueprint(const char* bp, lua_State* L) {
    return osc::renderer::shared_emitter_blueprints().get(bp, L) != nullptr;
}

// CreateEmitterAtEntity(entity, army, blueprint): where the entity is now, along the axes of
// the world, and on no entity from then on (exe 0x0065fdd0). The fire of a hit is made on the
// shell, which is gone at the end of the same tick.
static int l_CreateEmitterAtEntity(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) { lua_pushnil(L); return 1; }
    auto* entity = check_entity(L, 1);
    i32 army = static_cast<i32>(luaL_optnumber(L, 2, 0));
    const char* bp = luaL_optstring(L, 3, "");
    if (!has_emitter_blueprint(bp, L)) return 0;
    auto* fx = sim->effect_registry().create();
    fx->set_type(sim::EffectType::EMITTER_AT_ENTITY);
    if (entity) {
        const auto at = entity->position();
        fx->set_offset(at.x, at.y, at.z);
    }
    fx->set_army(army);
    fx->set_blueprint_path(bp);
    stamp_emitter_lifetime(sim, fx, bp, L);
    // For the log.
    spdlog::debug("CreateEmitterAtEntity: entity #{} bp='{}'",
                  entity ? entity->entity_id() : 0, bp);
    push_ieffect_table(L, fx);
    return 1;
}

// CreateEmitterOnEntity(entity, army, blueprintPath): it goes where the entity goes,
// and ends with it (exe 0x00665449).
static int l_CreateEmitterOnEntity(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) { lua_pushnil(L); return 1; }
    auto* entity = check_entity(L, 1);
    i32 army = static_cast<i32>(luaL_optnumber(L, 2, 0));
    const char* bp = luaL_optstring(L, 3, "");
    if (!has_emitter_blueprint(bp, L)) return 0;
    auto* fx = sim->effect_registry().create();
    fx->set_type(sim::EffectType::ATTACHED_EMITTER);
    fx->set_entity_id(entity ? entity->entity_id() : 0);
    fx->set_army(army);
    fx->set_blueprint_path(bp);
    stamp_emitter_lifetime(sim, fx, bp, L);
    spdlog::debug("CreateEmitterOnEntity: entity #{} bp='{}'",
                  entity ? entity->entity_id() : 0, bp);
    push_ieffect_table(L, fx);
    return 1;
}

// CreateEmitterAtBone(entity, boneIndex, army, blueprintPath): where the bone is now,
// turned as it is, and on no entity from then on (exe 0x0065fe60).
static int l_CreateEmitterAtBone(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) { lua_pushnil(L); return 1; }
    auto* entity = check_entity(L, 1);
    i32 bone = effect_opt_bone(entity, L, 2);
    i32 army = static_cast<i32>(luaL_optnumber(L, 3, 0));
    const char* bp = luaL_optstring(L, 4, "");
    if (!has_emitter_blueprint(bp, L)) return 0;
    auto* fx = sim->effect_registry().create();
    fx->set_type(sim::EffectType::EMITTER_AT_BONE);
    if (entity) {
        auto at = sim::entity_bone_world_position(*entity, bone);
        if (bone == -1) { // the middle of the body (DLL 0x1025e7ff)
            const auto middle = sim::entity_collide_box(*entity).centre;
            const auto from = entity->position();
            const auto up = sim::quat_rotate(
                entity->orientation(), {middle.x - from.x, middle.y - from.y, middle.z - from.z});
            at = {from.x + up.x, from.y + up.y, from.z + up.z};
        }
        sim::IEffect::Frame frame{{at.x, at.y, at.z}, {}};
        for (int i = 0; i < 3; ++i) {
            const auto axis = sim::entity_bone_world_axis(*entity, bone, i);
            frame.axes[i * 3] = axis.x;
            frame.axes[i * 3 + 1] = axis.y;
            frame.axes[i * 3 + 2] = axis.z;
        }
        fx->set_frame(frame);
    }
    fx->set_bone_index(bone);
    fx->set_army(army);
    fx->set_blueprint_path(bp);
    stamp_emitter_lifetime(sim, fx, bp, L);
    spdlog::debug("CreateEmitterAtBone: entity #{} bone {} bp='{}'",
                  entity ? entity->entity_id() : 0, bone, bp);
    push_ieffect_table(L, fx);
    return 1;
}

// CreateAttachedEmitter(entity, boneIndex, army, blueprintPath)
static int l_CreateAttachedEmitter(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) { lua_pushnil(L); return 1; }
    auto* entity = check_entity(L, 1);
    i32 bone = effect_opt_bone(entity, L, 2);
    i32 army = static_cast<i32>(luaL_optnumber(L, 3, 0));
    const char* bp = luaL_optstring(L, 4, "");
    if (!has_emitter_blueprint(bp, L)) return 0;
    auto* fx = sim->effect_registry().create();
    fx->set_type(sim::EffectType::ATTACHED_EMITTER);
    fx->set_entity_id(entity ? entity->entity_id() : 0);
    fx->set_bone_index(bone);
    fx->set_army(army);
    fx->set_blueprint_path(bp);
    stamp_emitter_lifetime(sim, fx, bp, L);
    spdlog::debug("CreateAttachedEmitter: entity #{} bone {} bp='{}'",
                  entity ? entity->entity_id() : 0, bone, bp);
    push_ieffect_table(L, fx);
    return 1;
}

// CreateTrail(entity, bone, army, blueprint). Like CreateAttachedEmitter, but the blueprint is
// one for a trail.
static int l_CreateTrail(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) { lua_pushnil(L); return 1; }
    auto* entity = check_entity(L, 1);
    i32 bone = effect_opt_bone(entity, L, 2);
    i32 army = static_cast<i32>(luaL_optnumber(L, 3, 0));
    const char* bp = luaL_optstring(L, 4, "");
    if (!has_emitter_blueprint(bp, L)) return 0;
    auto* fx = sim->effect_registry().create();
    fx->set_type(sim::EffectType::TRAIL_EMITTER);
    fx->set_entity_id(entity ? entity->entity_id() : 0);
    fx->set_bone_index(bone);
    fx->set_army(army);
    fx->set_blueprint_path(bp);
    stamp_emitter_lifetime(sim, fx, bp, L);
    spdlog::debug("CreateTrail: entity #{} bone {} bp='{}'",
                  entity ? entity->entity_id() : 0, bone, bp);
    push_ieffect_table(L, fx);
    return 1;
}

// OkayToMessWithArmy(army) -> bool: may the player whose input this is command that army? The
// scripts ask it before they change alliances, hand over units or blow them up.
static int l_OkayToMessWithArmy(lua_State* L) {
    const i32 army = static_cast<i32>(luaL_optnumber(L, 1, -1)) - 1; // Lua is 1-based
    const auto* sim = get_sim(L);
    lua_pushboolean(L, sim && sim->source_commands(army) ? 1 : 0);
    return 1;
}

// SetCommandSource(army, player, on): the army takes that player's orders from now on, or no
// more. Both count from 0, unlike everything else here (FAF's patch, SimSetCommandSource.cpp).
static int l_SetCommandSource(lua_State* L) {
    auto* sim = get_sim(L);
    auto* brain = sim ? sim->get_army(static_cast<i32>(lua_tonumber(L, 1))) : nullptr;
    const f64 player = lua_tonumber(L, 2);
    if (brain && player >= 0) brain->set_obeys(static_cast<u32>(player), lua_toboolean(L, 3) != 0);
    return 0;
}

// CreateBeamEmitter(blueprintPath, army)
static int l_CreateBeamEmitter(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) { lua_pushnil(L); return 1; }
    const char* bp = luaL_optstring(L, 1, "");
    i32 army = static_cast<i32>(luaL_optnumber(L, 2, 0));
    auto* fx = sim->effect_registry().create();
    fx->set_type(sim::EffectType::BEAM_EMITTER);
    fx->set_army(army);
    fx->set_blueprint_path(bp);
    push_ieffect_table(L, fx);
    return 1;
}

// CreateAttachedBeam(entity, bone, army, length, thickness, blueprintPath)
static int l_CreateAttachedBeam(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) { lua_pushnil(L); return 1; }
    auto* entity = check_entity(L, 1);
    i32 bone = effect_opt_bone(entity, L, 2);
    i32 army = static_cast<i32>(luaL_optnumber(L, 3, 0));
    const char* bp = luaL_optstring(L, 6, "");
    auto* fx = sim->effect_registry().create();
    fx->set_type(sim::EffectType::ATTACHED_BEAM);
    fx->set_entity_id(entity ? entity->entity_id() : 0);
    fx->set_bone_index(bone);
    fx->set_army(army);
    fx->set_blueprint_path(bp);
    fx->set_param("LENGTH", luaL_optnumber(L, 4, 1.0));
    fx->set_param("THICKNESS", luaL_optnumber(L, 5, 0.1));
    push_ieffect_table(L, fx);
    return 1;
}

// AttachBeamToEntity(emitter, entity, bone, army) -> emitter
static int l_AttachBeamToEntity(lua_State* L) {
    // The emitter by its id, since it may be gone.
    auto* sim = get_sim(L);
    if (lua_istable(L, 1) && sim) {
        lua_pushstring(L, "_c_id");
        lua_rawget(L, 1);
        u32 id = lua_isnumber(L, -1) ? static_cast<u32>(lua_tonumber(L, -1)) : 0;
        lua_pop(L, 1);
        auto* fx = id ? sim->effect_registry().find(id) : nullptr;
        if (fx) {
            auto* entity = check_entity(L, 2);
            fx->set_entity_id(entity ? entity->entity_id() : 0);
            fx->set_bone_index(effect_opt_bone(entity, L, 3));
        }
    }
    lua_pushvalue(L, 1); // return emitter
    return 1;
}

// AttachBeamEntityToEntity(startEntity, startBone, endEntity, endBone, army, blueprint), and
// CreateBeamEntityToEntity.
static int l_AttachBeamEntityToEntity(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) { lua_pushnil(L); return 1; }
    auto* start_ent = check_entity(L, 1);
    auto* end_ent = check_entity(L, 3);
    // Each bone belongs to its own entity.
    i32 start_bone = effect_opt_bone(start_ent, L, 2);
    i32 end_bone = effect_opt_bone(end_ent, L, 4);
    i32 army = static_cast<i32>(luaL_optnumber(L, 5, 0));
    const char* bp = luaL_optstring(L, 6, "");
    auto* fx = sim->effect_registry().create();
    fx->set_type(sim::EffectType::BEAM_ENTITY_TO_ENTITY);
    fx->set_entity_id(start_ent ? start_ent->entity_id() : 0);
    fx->set_bone_index(start_bone);
    fx->set_target_entity_id(end_ent ? end_ent->entity_id() : 0);
    fx->set_target_bone_index(end_bone);
    fx->set_army(army);
    fx->set_blueprint_path(bp);
    push_ieffect_table(L, fx);
    return 1;
}

// CreateLightParticle(entity, bone, army, size, duration, glowTexture, rampTexture), and
// CreateLightParticleIntel.
static int l_CreateLightParticle(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) return 0;
    auto* entity = check_entity(L, 1);
    i32 bone = effect_opt_bone(entity, L, 2);
    i32 army = static_cast<i32>(luaL_optnumber(L, 3, 0));
    f32 size = static_cast<f32>(luaL_optnumber(L, 4, 1.0));
    f32 duration = static_cast<f32>(luaL_optnumber(L, 5, 1.0));
    const char* glow = luaL_optstring(L, 6, "");
    const char* ramp = luaL_optstring(L, 7, "");
    auto* fx = sim->effect_registry().create();
    fx->set_type(sim::EffectType::LIGHT_PARTICLE);
    fx->set_entity_id(entity ? entity->entity_id() : 0);
    fx->set_bone_index(bone);
    fx->set_army(army);
    fx->set_light_size(size);
    fx->set_light_duration(duration);
    fx->set_glow_texture(glow);
    fx->set_ramp_texture(ramp);
    // In ticks. It ends by itself also when nobody draws it.
    const f32 lifetime_seconds = duration * 0.1f;
    if (lifetime_seconds > 0.0f) {
        fx->set_param("LIFETIME", lifetime_seconds);
        fx->set_birth_time(sim->game_time());
    }
    // No script uses a result.
    return 0;
}

// CreateDecal(position, heading, tex1, tex2, shaderType, sizeX, sizeZ, lod, duration, army,
// fidelity)
static int l_CreateDecal(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) { lua_pushnil(L); return 1; }
    auto* fx = sim->effect_registry().create();
    fx->set_type(sim::EffectType::DECAL);
    if (lua_istable(L, 1)) {
        lua_rawgeti(L, 1, 1); lua_rawgeti(L, 1, 2); lua_rawgeti(L, 1, 3);
        fx->set_offset(
            static_cast<f32>(lua_tonumber(L, -3)),
            static_cast<f32>(lua_tonumber(L, -2)),
            static_cast<f32>(lua_tonumber(L, -1)));
        lua_pop(L, 3);
    }
    fx->set_param("ROTATION", luaL_optnumber(L, 2, 0));
    fx->set_blueprint_path(luaL_optstring(L, 3, ""));     // tex1 (albedo)
    fx->set_glow_texture(luaL_optstring(L, 4, ""));       // tex2 (normals)
    fx->set_ramp_texture(luaL_optstring(L, 5, "Albedo")); // shader type
    fx->set_param("WIDTH", luaL_optnumber(L, 6, 1));
    fx->set_param("HEIGHT", luaL_optnumber(L, 7, 1));
    fx->set_param("LOD_CUTOFF", luaL_optnumber(L, 8, 200));
    f64 lifetime = luaL_optnumber(L, 9, 0);
    fx->set_param("LIFETIME", lifetime);
    if (lifetime > 0) fx->set_birth_time(sim->game_time());
    fx->set_army(static_cast<i32>(luaL_optnumber(L, 10, -1)));
    fx->set_param("FIDELITY", luaL_optnumber(L, 11, 0));
    push_ieffect_table(L, fx);
    return 1;
}

// CreateSplat(position, heading, texture, sizeX, sizeZ, lod, duration, army, fidelity). No
// results, as in retail (exe 0x00675c1d); a splat goes when its duration is over.
static int l_CreateSplat(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) return 0;
    auto* fx = sim->effect_registry().create();
    fx->set_type(sim::EffectType::SPLAT);
    if (lua_istable(L, 1)) {
        lua_rawgeti(L, 1, 1); lua_rawgeti(L, 1, 2); lua_rawgeti(L, 1, 3);
        fx->set_offset(
            static_cast<f32>(lua_tonumber(L, -3)),
            static_cast<f32>(lua_tonumber(L, -2)),
            static_cast<f32>(lua_tonumber(L, -1)));
        lua_pop(L, 3);
    }
    fx->set_param("ROTATION", luaL_optnumber(L, 2, 0));
    fx->set_blueprint_path(luaL_optstring(L, 3, ""));
    fx->set_param("WIDTH", luaL_optnumber(L, 4, 1));
    fx->set_param("HEIGHT", luaL_optnumber(L, 5, 1));
    fx->set_param("LOD_CUTOFF", luaL_optnumber(L, 6, 200));
    f64 lifetime = luaL_optnumber(L, 7, 0);
    fx->set_param("LIFETIME", lifetime);
    if (lifetime > 0) fx->set_birth_time(sim->game_time());
    fx->set_army(static_cast<i32>(luaL_optnumber(L, 8, -1)));
    fx->set_param("FIDELITY", luaL_optnumber(L, 9, 0));
    return 0;
}

// CreateSplatOnBone(entity, offset, boneName, texture, sizeX, sizeZ, lod, duration, army). The
// bone is a name.
static int l_CreateSplatOnBone(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) return 0;

    // The bone is argument 3.
    auto* entity = check_entity(L, 1);
    f32 ox = 0, oy = 0, oz = 0;
    if (lua_istable(L, 2)) {
        lua_rawgeti(L, 2, 1); lua_rawgeti(L, 2, 2); lua_rawgeti(L, 2, 3);
        ox = static_cast<f32>(lua_tonumber(L, -3));
        oy = static_cast<f32>(lua_tonumber(L, -2));
        oz = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 3);
    }
    i32 bone = effect_opt_bone(entity, L, 3);

    auto* fx = sim->effect_registry().create();
    fx->set_type(sim::EffectType::SPLAT);
    if (entity) {
        fx->set_entity_id(entity->entity_id());
        // Where the bone is and the way it faces, now: a splat stays where it
        // was made. The bone turns the offset (EXE 0x675ff6, 0x676007), and the
        // splat's own angle is minus the heading (0x673fdf to 0x674077).
        const auto at = sim::entity_bone_world_position(*entity, bone);
        const auto x = sim::entity_bone_world_axis(*entity, bone, 0);
        const auto y = sim::entity_bone_world_axis(*entity, bone, 1);
        const auto z = sim::entity_bone_world_axis(*entity, bone, 2);
        fx->set_offset(at.x + x.x * ox + y.x * oy + z.x * oz,
                       at.y + x.y * ox + y.y * oy + z.y * oz,
                       at.z + x.z * ox + y.z * oy + z.z * oz);
        fx->set_param("ROTATION", -maths::atan2(z.x, z.z));
    } else {
        fx->set_offset(ox, oy, oz);
    }
    fx->set_bone_index(bone);
    fx->set_blueprint_path(luaL_optstring(L, 4, ""));
    fx->set_param("WIDTH", luaL_optnumber(L, 5, 1));
    fx->set_param("HEIGHT", luaL_optnumber(L, 6, 1));
    fx->set_param("LOD_CUTOFF", luaL_optnumber(L, 7, 200));
    f64 lifetime = luaL_optnumber(L, 8, 0);
    fx->set_param("LIFETIME", lifetime);
    if (lifetime > 0) fx->set_birth_time(sim->game_time());
    fx->set_army(static_cast<i32>(luaL_optnumber(L, 9, -1)));
    return 0;
}

/// By name or number; 0 if there is none.
static i32 manip_resolve_bone(const sim::Entity* e, lua_State* L, int arg) {
    auto* bd = e->bone_data();
    if (!bd) return 0;
    if (lua_type(L, arg) == LUA_TSTRING) {
        std::string name = lua_tostring(L, arg);
        i32 idx = bd->find_bone(name);
        return (idx >= 0) ? idx : 0;
    }
    if (lua_type(L, arg) == LUA_TNUMBER) {
        i32 idx = static_cast<i32>(lua_tonumber(L, arg));
        return bd->is_valid(idx) ? idx : 0;
    }
    return 0;
}

/// The metatable of moho.<class>, and the note on the manipulator which table is its own.
/// `cache_key` is not used.
static void set_manip_metatable(lua_State* L, int table_idx,
                                 const char* cache_key,
                                 const char* moho_class_name) {
    (void)cache_key;
    osc::lua::set_instance_metatable(L, table_idx, moho_class_name, nullptr);

    // So that its pointer can be cleared when the manipulator is freed.
    lua_pushstring(L, "_c_object");
    lua_rawget(L, table_idx);
    if (lua_islightuserdata(L, -1)) {
        auto* m = static_cast<sim::Manipulator*>(lua_touserdata(L, -1));
        if (m) {
            if (const auto* owner = m->owner()) {
                lua_pushstring(L, "_c_unit");
                lua_pushlightuserdata(L, m->owner());
                lua_rawset(L, table_idx);
                lua_pushstring(L, "_c_owner_id");
                lua_pushnumber(L, owner->entity_id());
                lua_rawset(L, table_idx);
                lua_pushstring(L, "_c_sim_gen");
                lua_pushnumber(L, sim::SimState::sim_generation());
                lua_rawset(L, table_idx);
            }
            lua_pushvalue(L, table_idx);
            m->set_lua_wrapper_ref(luaL_ref(L, LUA_REGISTRYINDEX));
        }
    }
    lua_pop(L, 1);
}

static int l_CreateRotator(lua_State* L) {
    auto* unit = check_unit(L, 1);
    if (!unit) return stub_dummy_object(L);

    i32 bone = manip_resolve_bone(unit, L, 2);

    char axis = 'y';
    if (lua_type(L, 3) == LUA_TSTRING) {
        const char* s = lua_tostring(L, 3);
        if (s[0] == 'x' || s[0] == 'X') axis = 'x';
        else if (s[0] == 'z' || s[0] == 'Z') axis = 'z';
    }

    auto manip = std::make_unique<sim::RotateManipulator>();
    manip->set_bone_index(bone);
    manip->set_axis(axis);

    if (lua_type(L, 4) == LUA_TNUMBER) {
        manip->set_goal(static_cast<f32>(lua_tonumber(L, 4)));
    }
    if (lua_type(L, 5) == LUA_TNUMBER) {
        manip->set_speed(static_cast<f32>(lua_tonumber(L, 5)));
    }
    if (lua_type(L, 6) == LUA_TNUMBER) {
        manip->set_accel(static_cast<f32>(lua_tonumber(L, 6)));
    }
    if (lua_type(L, 7) == LUA_TNUMBER) {
        manip->set_target_speed(static_cast<f32>(lua_tonumber(L, 7)));
    }

    auto* raw = unit->add_manipulator(std::move(manip));

    lua_newtable(L);
    int tbl = lua_gettop(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, raw);
    lua_rawset(L, tbl);

    set_manip_metatable(L, tbl, "__osc_rotate_mt", "RotateManipulator");
    return 1;
}

static int l_CreateAnimator(lua_State* L) {
    auto* unit = check_unit(L, 1);
    if (!unit) return stub_dummy_object(L);

    auto manip = std::make_unique<sim::AnimManipulator>();
    auto* raw = unit->add_manipulator(std::move(manip));

    // The turret of a weapon is made in l_CreateAimController.

    lua_newtable(L);
    int tbl = lua_gettop(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, raw);
    lua_rawset(L, tbl);

    set_manip_metatable(L, tbl, "__osc_anim_mt", "AnimationManipulator");
    return 1;
}

static int l_CreateSlider(lua_State* L) {
    auto* unit = check_unit(L, 1);
    if (!unit) return stub_dummy_object(L);

    i32 bone = manip_resolve_bone(unit, L, 2);

    auto* raw = static_cast<sim::SlideManipulator*>(
        unit->add_manipulator(std::make_unique<sim::SlideManipulator>()));
    raw->set_bone_index(bone);
    // Goal and speed are taken in the units that the last argument says.
    raw->set_world_units(lua_toboolean(L, 7) != 0);
    if (lua_type(L, 3) == LUA_TNUMBER &&
        lua_type(L, 4) == LUA_TNUMBER &&
        lua_type(L, 5) == LUA_TNUMBER) {
        raw->set_goal(static_cast<f32>(lua_tonumber(L, 3)),
                      static_cast<f32>(lua_tonumber(L, 4)),
                      static_cast<f32>(lua_tonumber(L, 5)));
    }
    if (lua_type(L, 6) == LUA_TNUMBER) {
        raw->set_speed(static_cast<f32>(lua_tonumber(L, 6)));
    }

    lua_newtable(L);
    int tbl = lua_gettop(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, raw);
    lua_rawset(L, tbl);

    set_manip_metatable(L, tbl, "__osc_slide_mt", "SlideManipulator");
    return 1;
}

static int l_CreateAimController(lua_State* L) {
    // Argument 1 is a weapon, or a unit. A weapon's table has _c_unit.
    sim::Weapon* weapon = check_weapon(L, 1);
    sim::Unit* unit = check_owner_unit(L, 1);
    if (!unit) unit = check_unit(L, 1);

    const char* label = lua_type(L, 2) == LUA_TSTRING ? lua_tostring(L, 2) : "";

    // OSC_AIMCENSUS logs each call.
    static const bool aim_census = std::getenv("OSC_AIMCENSUS") != nullptr;
    if (aim_census) {
        spdlog::info("AIMCENSUS create label='{}' unitResolved={} weapon={} "
                     "args={}", label, unit ? 1 : 0, weapon ? 1 : 0,
                     lua_gettop(L));
    }

    if (!unit) return stub_dummy_object(L);

    auto manip = std::make_unique<sim::AimManipulator>();

    // Argument 2 is the label, 3 the bone that yaws.
    if (lua_gettop(L) >= 3) {
        manip->set_yaw_bone(manip_resolve_bone(unit, L, 3));
    }
    if (lua_gettop(L) >= 4) {
        manip->set_pitch_bone(manip_resolve_bone(unit, L, 4));
    }
    if (lua_gettop(L) >= 5) {
        manip->set_muzzle_bone(manip_resolve_bone(unit, L, 5));
    }

    auto* raw = unit->add_manipulator(std::move(manip));

    // The weapon keeps its turret with the label, since SetFireControl names one of them.
    if (weapon)
        weapon->add_aim_controller(label,
                                   static_cast<sim::AimManipulator*>(raw));

    lua_newtable(L);
    int tbl = lua_gettop(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, raw);
    lua_rawset(L, tbl);

    set_manip_metatable(L, tbl, "__osc_aim_mt", "AimManipulator");
    return 1;
}

static int l_CreateBuilderArmController(lua_State* L) {
    auto* unit = check_unit(L, 1);
    if (!unit) return stub_dummy_object(L);

    auto manip = std::make_unique<sim::AimManipulator>();
    // It turns to the work and home by itself.
    manip->set_builder_arm();

    if (lua_gettop(L) >= 2) {
        manip->set_yaw_bone(manip_resolve_bone(unit, L, 2));
    }
    if (lua_gettop(L) >= 3) {
        manip->set_pitch_bone(manip_resolve_bone(unit, L, 3));
    }
    if (lua_gettop(L) >= 4) {
        manip->set_muzzle_bone(manip_resolve_bone(unit, L, 4));
    }

    auto* raw = unit->add_manipulator(std::move(manip));

    lua_newtable(L);
    int tbl = lua_gettop(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, raw);
    lua_rawset(L, tbl);

    set_manip_metatable(L, tbl, "__osc_builder_arm_mt", "BuilderArmManipulator");
    return 1;
}

static int l_CreateCollisionDetector(lua_State* L) {
    auto* unit = check_unit(L, 1);
    if (!unit) return stub_dummy_object(L);

    auto manip = std::make_unique<sim::CollisionDetectorManipulator>();
    auto* raw = unit->add_manipulator(std::move(manip));

    lua_newtable(L);
    int tbl = lua_gettop(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, raw);
    lua_rawset(L, tbl);

    set_manip_metatable(L, tbl, "__osc_coldet_mt", "CollisionManipulator");
    return 1;
}

// == CreateFootPlantController(unit, footBone, kneeBone, hipBone, straightLegs, maxFootFall) ==
static int l_CreateFootPlantController(lua_State* L) {
    auto* unit = check_unit(L, 1);
    if (!unit) return stub_dummy_object(L);

    auto manip = std::make_unique<sim::FootPlantManipulator>();
    if (lua_gettop(L) >= 2) manip->set_foot_bone(manip_resolve_bone(unit, L, 2));
    if (lua_gettop(L) >= 3) manip->set_knee_bone(manip_resolve_bone(unit, L, 3));
    if (lua_gettop(L) >= 4) manip->set_hip_bone(manip_resolve_bone(unit, L, 4));
    if (lua_gettop(L) >= 5) manip->set_straight_legs(lua_toboolean(L, 5) != 0);
    if (lua_gettop(L) >= 6) manip->set_max_foot_fall(static_cast<f32>(luaL_optnumber(L, 6, 0.0)));

    auto* raw = unit->add_manipulator(std::move(manip));

    lua_newtable(L);
    int tbl = lua_gettop(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, raw);
    lua_rawset(L, tbl);

    set_manip_metatable(L, tbl, "__osc_footplant_mt", "FootPlantManipulator");
    return 1;
}

// == CreateSlaver(unit, slaveBone, masterBone) ==
static int l_CreateSlaver(lua_State* L) {
    auto* unit = check_unit(L, 1);
    if (!unit) return stub_dummy_object(L);

    auto manip = std::make_unique<sim::SlaverManipulator>();
    if (lua_gettop(L) >= 2) manip->set_slave_bone(manip_resolve_bone(unit, L, 2));
    if (lua_gettop(L) >= 3) manip->set_master_bone(manip_resolve_bone(unit, L, 3));

    auto* raw = unit->add_manipulator(std::move(manip));

    lua_newtable(L);
    int tbl = lua_gettop(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, raw);
    lua_rawset(L, tbl);

    set_manip_metatable(L, tbl, "__osc_slaver_mt", "SlaveManipulator");
    return 1;
}

// == CreateStorageManip(unit, bone, resource, minX, minY, minZ, maxX, maxY, maxZ) ==
// The part that shows how full a store is. The arguments are taken and nothing is moved yet.
static int l_CreateStorageManip(lua_State* L) {
    auto* unit = check_unit(L, 1);
    if (!unit) return stub_dummy_object(L);

    auto manip = std::make_unique<sim::StorageManipulator>();
    auto* raw = unit->add_manipulator(std::move(manip));

    lua_newtable(L);
    int tbl = lua_gettop(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, raw);
    lua_rawset(L, tbl);

    set_manip_metatable(L, tbl, "__osc_storage_mt", "StorageManipulator");
    return 1;
}

static int l_CreateThrustController(lua_State* L) {
    auto* unit = check_unit(L, 1);
    if (!unit) return stub_dummy_object(L);

    auto manip = std::make_unique<sim::ThrustManipulator>();
    auto* raw = unit->add_manipulator(std::move(manip));

    lua_newtable(L);
    int tbl = lua_gettop(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, raw);
    lua_rawset(L, tbl);

    set_manip_metatable(L, tbl, "__osc_thrust_mt", "ThrustManipulator");
    return 1;
}

static int l_CreateResourceDeposit(lua_State* L) {
    auto* sim_state = get_sim(L);
    if (!sim_state) return 0;

    const char* type_str = luaL_optstring(L, 1, "Mass");
    f32 x = static_cast<f32>(luaL_optnumber(L, 2, 0.0));
    f32 y = static_cast<f32>(luaL_optnumber(L, 3, 0.0));
    f32 z = static_cast<f32>(luaL_optnumber(L, 4, 0.0));
    f32 size = static_cast<f32>(luaL_optnumber(L, 5, 1.0));

    sim::ResourceDeposit dep;
    dep.x = x;
    dep.y = y;
    dep.z = z;
    dep.size = size;
    if (type_str && (type_str[0] == 'H' || type_str[0] == 'h'))
        dep.type = sim::ResourceDeposit::Hydrocarbon;
    else
        dep.type = sim::ResourceDeposit::Mass;

    sim_state->add_resource_deposit(dep);
    // In the log, whether it is under water, because that decides who can build there.
    const char* where = "?";
    if (auto* t = sim_state->terrain()) {
        where = t->get_terrain_height(dep.x, dep.z) < t->water_elevation()
                    ? "UNDERWATER"
                    : "land";
        if (!t->has_water()) where = "land";
    }
    spdlog::debug("[deposit] #{} {} at ({:.1f},{:.1f}) size={:.1f} {}",
                  sim_state->resource_deposits().size(),
                  dep.type == sim::ResourceDeposit::Hydrocarbon ? "Hydrocarbon"
                                                                : "Mass",
                  dep.x, dep.z, dep.size, where);
    return 0;
}

static int l_WaitFor(lua_State* L) {
    if (!lua_istable(L, 1)) return 0;

    lua_pushstring(L, "_c_object");
    lua_rawget(L, 1);
    auto* waitable = lua_isuserdata(L, -1)
                         ? static_cast<sim::Waitable*>(lua_touserdata(L, -1))
                         : nullptr;
    lua_pop(L, 1);

    // The table may be older than the object.
    if (!sim::Waitable::is_live(Side::Match, waitable)) return 0;

    if (waitable->is_cancelled()) return 0;

    if (waitable->is_done()) return 0;

    // OSC_WAIT_TRACE=1 logs what each thread waits for.
    static const bool wait_trace = std::getenv("OSC_WAIT_TRACE") != nullptr;
    if (wait_trace) {
        spdlog::info("WAITFOR park: {}", waitable->describe());
    }

    // Whoever owns the waitable wakes the thread.
    lua_pushlightuserdata(L, waitable);
    return lua_yield(L, 1);
}

// == CreateEconomyEvent(unit, energy, mass, timeInSeconds[, progress]) ==
static int l_CreateEconomyEvent(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) { lua_pushnil(L); return 1; }

    auto* unit = check_entity(L, 1);
    if (!unit || !unit->is_unit())
        return luaL_error(L, "CreateEconomyEvent: argument 1 is not a living unit");
    f64 energy = luaL_optnumber(L, 2, 0.0);
    f64 mass = luaL_optnumber(L, 3, 0.0);
    f64 duration = luaL_optnumber(L, 4, 0.0);

    auto& event = sim->create_economy_event(unit->entity_id(), mass, energy, duration);
    if (lua_isfunction(L, 5)) {
        lua_pushvalue(L, 5);
        event.progress_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    }

    lua_newtable(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, static_cast<sim::Waitable*>(&event));
    lua_rawset(L, -3);
    set_instance_metatable(L, lua_gettop(L), "EconomyEvent", nullptr);
    lua_pushvalue(L, -1);
    event.lua_handle_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    return 1;
}

// EconomyEventIsDone(handle) -> bool
static int l_EconomyEventIsDone(lua_State* L) {
    if (!lua_istable(L, 1)) { lua_pushboolean(L, 1); return 1; }
    lua_pushstring(L, "_c_object");
    lua_rawget(L, 1);
    auto* waitable = lua_isuserdata(L, -1)
                         ? static_cast<sim::Waitable*>(lua_touserdata(L, -1))
                         : nullptr;
    lua_pop(L, 1);
    // A removed event's handle holds a null (SimState::erase_economy_event).
    lua_pushboolean(L, !waitable || waitable->is_done() ? 1 : 0);
    return 1;
}

// RemoveEconomyEvent(unit, handle) — what was already paid stays paid
static int l_RemoveEconomyEvent(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim || !lua_istable(L, 2)) return 0;
    lua_pushstring(L, "_c_object");
    lua_rawget(L, 2);
    auto* waitable = lua_isuserdata(L, -1)
                         ? static_cast<sim::Waitable*>(lua_touserdata(L, -1))
                         : nullptr;
    lua_pop(L, 1);
    if (waitable) sim->remove_economy_event(static_cast<sim::EconomyEvent*>(waitable));
    return 0;
}

// ArmyIsCivilian(army_index) -> bool
static int l_ArmyIsCivilian(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) { lua_pushboolean(L, 0); return 1; }
    i32 idx = resolve_army(L, 1, sim);
    if (idx < 0 || static_cast<size_t>(idx) >= sim->army_count()) {
        lua_pushboolean(L, 0);
        return 1;
    }
    auto* brain = sim->get_army(idx);
    lua_pushboolean(L, brain && brain->is_civilian() ? 1 : 0);
    return 1;
}

// ArmyIsOutOfGame(army) -> bool: what SetArmyOutOfGame has set, and nothing else. The scripts
// that watch for defeat pass over such an army.
static int l_ArmyIsOutOfGame(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) { lua_pushboolean(L, 0); return 1; }
    i32 idx = resolve_army(L, 1, sim);
    if (idx < 0 || static_cast<size_t>(idx) >= sim->army_count()) {
        lua_pushboolean(L, 0);
        return 1;
    }
    auto* brain = sim->get_army(idx);
    lua_pushboolean(L, brain && brain->is_out_of_game() ? 1 : 0);
    return 1;
}

// EntityCategoryCount(category, units_table) -> number
static int l_EntityCategoryCount(lua_State* L) {
    if (!osc::lua::is_category(L, 1) || !lua_istable(L, 2)) {
        lua_pushnumber(L, 0);
        return 1;
    }
    int count = 0;
    for (int i = 1; ; i++) {
        lua_rawgeti(L, 2, i);
        if (lua_isnil(L, -1)) { lua_pop(L, 1); break; }
        if (!lua_istable(L, -1)) { lua_pop(L, 1); continue; }

        int unit_tbl = lua_gettop(L);
        auto* entity = check_entity(L, unit_tbl);
        if (entity && entity->is_unit()) {
            auto* unit = static_cast<sim::Unit*>(entity);
            if (osc::lua::unit_matches_category(L, 1, unit->categories())) {
                count++;
            }
        }
        lua_pop(L, 1);
    }
    lua_pushnumber(L, count);
    return 1;
}

// GetUnitBlueprintByName(bp_id) -> blueprint table or nil
static int l_GetUnitBlueprintByName(lua_State* L) {
    const char* bp_id = luaL_checkstring(L, 1);
    // The keys of __blueprints are in lower case.
    std::string bp_key(bp_id);
    std::transform(bp_key.begin(), bp_key.end(), bp_key.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_pushnil(L);
        return 1;
    }
    lua_pushstring(L, bp_key.c_str());
    lua_rawget(L, -2);
    lua_remove(L, -2); // remove __blueprints table
    return 1;
}

// EntityCategoryContains(category, entity) -> bool
static int l_EntityCategoryContains(lua_State* L) {
    // For the log: how often, and with a table or a name.
    if (osc::sim::intel_probe::enabled()) {
        auto& c = osc::sim::intel_probe::g_counters;
        c.cat_calls.fetch_add(1, std::memory_order_relaxed);
        if (lua_isstring(L, 2))
            c.cat_string_arg.fetch_add(1, std::memory_order_relaxed);
        else if (lua_istable(L, 2))
            c.cat_table_arg.fetch_add(1, std::memory_order_relaxed);
    }
    if (!osc::lua::is_category(L, 1)) {
        lua_pushboolean(L, 0);
        return 1;
    }
    if (lua_istable(L, 2)) {
        auto* entity = check_entity(L, 2);
        // Any entity with a blueprint. engine_bindings.cpp has a function of the same name for
        // the other states.
        if (!entity) {
            lua_pushboolean(L, 0);
            return 1;
        }
        // A projectile's categories are in its blueprint.
        bool match = osc::lua::entity_matches_category(L, 1, *entity);
        lua_pushboolean(L, match ? 1 : 0);
        return 1;
    }
    // A blueprint's name will do as well (exe 0x00760fa0).
    if (lua_isstring(L, 2)) {
        const char* id = lua_tostring(L, 2);
        auto* sim = get_sim(L);
        const auto* store = sim ? sim->blueprint_store() : nullptr;
        const auto* entry = store ? store->find(id) : nullptr;
        using osc::blueprints::BlueprintType;
        auto kind = osc::lua::CategoryOf::Other;
        if (!store || (entry && entry->type == BlueprintType::Unit))
            kind = osc::lua::CategoryOf::Unit;
        else if (entry && entry->type == BlueprintType::Projectile)
            kind = osc::lua::CategoryOf::Projectile;
        lua_pushboolean(L, osc::lua::blueprint_matches_category(L, 1, id, kind) ? 1 : 0);
        return 1;
    }
    lua_pushboolean(L, 0);
    return 1;
}

// Keeps what matches, or what does not. The entries may be units or blueprint names.
static int category_filter(lua_State* L, bool keep_matches) {
    lua_newtable(L);
    int result = lua_gettop(L);
    int out_idx = 1;

    if (!osc::lua::is_category(L, 1) || !lua_istable(L, 2)) return 1;
    auto* sim = get_sim(L);
    auto* store = sim ? sim->blueprint_store() : nullptr;

    for (int i = 1; ; i++) {
        lua_rawgeti(L, 2, i);
        if (lua_isnil(L, -1)) { lua_pop(L, 1); break; }
        const int entry_idx = lua_gettop(L);
        bool matches = false;

        if (lua_type(L, entry_idx) == LUA_TSTRING) {
            if (store) {
                if (const auto* be = store->find(lua_tostring(L, entry_idx))) {
                    std::unordered_set<std::string> bp_cats;
                    store->push_lua_table(*be, L);
                    lua_pushstring(L, "CategoriesHash");
                    lua_rawget(L, -2);
                    if (lua_istable(L, -1)) {
                        const int hash_tbl = lua_gettop(L);
                        lua_pushnil(L);
                        while (lua_next(L, hash_tbl) != 0) {
                            if (lua_type(L, -2) == LUA_TSTRING)
                                bp_cats.insert(lua_tostring(L, -2));
                            lua_pop(L, 1);
                        }
                    }
                    lua_pop(L, 2); // CategoriesHash, bp table
                    if (!bp_cats.empty())
                        matches = osc::lua::categories_match(L, 1, bp_cats);
                }
            }
        } else if (lua_istable(L, entry_idx)) {
            auto* entity = check_entity(L, entry_idx);
            if (entity && entity->is_unit()) {
                auto* unit = static_cast<sim::Unit*>(entity);
                matches =
                    osc::lua::unit_matches_category(L, 1, unit->categories());
            }
        } else {
            lua_pop(L, 1);
            continue;
        }

        if (matches == keep_matches) {
            lua_pushnumber(L, out_idx++);
            lua_pushvalue(L, entry_idx);
            lua_rawset(L, result);
        }
        lua_pop(L, 1); // pop entry
    }
    return 1;
}

// EntityCategoryFilterDown(category, unitList) -> filtered table
static int l_EntityCategoryFilterDown(lua_State* L) {
    return category_filter(L, true);
}

// EntityCategoryFilterOut(category, unitList) -> filtered table
static int l_EntityCategoryFilterOut(lua_State* L) {
    return category_filter(L, false);
}

// EntityCategoryGetUnitList(category) -> table of blueprint IDs
static int l_EntityCategoryGetUnitList(lua_State* L) {
    lua_newtable(L);
    int result = lua_gettop(L);
    int out_idx = 1;

    auto* sim = get_sim(L);
    if (!sim || !sim->blueprint_store() || !osc::lua::is_category(L, 1)) return 1;

    auto* store = sim->blueprint_store();
    auto entries = store->get_all(blueprints::BlueprintType::Unit);
    for (const auto* entry : entries) {
        store->push_lua_table(*entry, L);
        int bp_tbl = lua_gettop(L);

        // From CategoriesHash.
        lua_pushstring(L, "CategoriesHash");
        lua_gettable(L, bp_tbl);
        if (lua_istable(L, -1)) {
            // Collect category strings into a set
            std::unordered_set<std::string> bp_cats;
            int hash_tbl = lua_gettop(L);
            lua_pushnil(L);
            while (lua_next(L, hash_tbl) != 0) {
                if (lua_isstring(L, -2))
                    bp_cats.insert(lua_tostring(L, -2));
                lua_pop(L, 1);
            }

            if (osc::lua::categories_match(L, 1, bp_cats)) {
                lua_pushnumber(L, out_idx++);
                lua_pushstring(L, entry->id.c_str());
                lua_rawset(L, result);
            }
        }
        lua_pop(L, 2); // CategoriesHash + bp_table
    }
    return 1;
}

// A rectangle as scripts pass it: with x0, y0, x1, y1, or as four numbers. y is the map's z.
// GetUnitsInRect(x1, z1, x2, z2) or (rect) -> units, or nil.
static void read_rect_arg(lua_State* L, int idx, const char* binding,
                          f32& x0, f32& z0, f32& x1, f32& z1) {
    x0 = z0 = x1 = z1 = 0.0f;
    if (lua_istable(L, idx)) {
        int matched = 0;
        auto field = [&](const char* key, int arr, f32& out) {
            lua_pushstring(L, key);
            lua_rawget(L, idx);
            if (!lua_isnumber(L, -1)) {
                lua_pop(L, 1);
                lua_rawgeti(L, idx, arr);
            }
            if (lua_isnumber(L, -1)) {
                out = static_cast<f32>(lua_tonumber(L, -1));
                ++matched;
            }
            lua_pop(L, 1);
        };
        field("x0", 1, x0);
        field("y0", 2, z0);
        field("x1", 3, x1);
        field("y1", 4, z1);

        // A table without any of the keys: said in the log, for it would look like an empty
        // answer.
        if (matched == 0 && table_has_entries(L, idx))
            warn_unreadable_table(binding, idx, "x0/y0/x1/y1 or [1]..[4]");
    } else {
        x0 = static_cast<f32>(lua_tonumber(L, idx));
        z0 = static_cast<f32>(lua_tonumber(L, idx + 1));
        x1 = static_cast<f32>(lua_tonumber(L, idx + 2));
        z1 = static_cast<f32>(lua_tonumber(L, idx + 3));
    }
}

static int l_GetUnitsInRect(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) { lua_pushnil(L); return 1; }

    f32 x0, z0, x1, z1;
    read_rect_arg(L, 1, "GetUnitsInRect", x0, z0, x1, z1);

    auto ids = sim->entity_registry().collect_in_rect(x0, z0, x1, z1, /*with_going=*/true);

    // nil and no empty table when there are none.
    bool found_any = false;
    lua_newtable(L);
    int result = lua_gettop(L);
    int idx = 1;
    for (u32 eid : ids) { // what was destroyed this tick is still there (0x00762410)
        auto* entity = sim->entity_registry().find(eid);
        if (!entity || !entity->is_unit()) continue;
        auto* unit = static_cast<sim::Unit*>(entity);
        if (unit->lua_table_ref() < 0) continue;

        lua_pushnumber(L, idx++);
        lua_rawgeti(L, LUA_REGISTRYINDEX, unit->lua_table_ref());
        lua_rawset(L, result);
        found_any = true;
    }

    if (!found_any) {
        lua_pop(L, 1); // pop empty table
        lua_pushnil(L);
    }
    return 1;
}

static int l_DebugGetSelection(lua_State* L) {
    auto* sim = get_sim(L);
    auto* ih = get_input_handler(L);

    lua_newtable(L);
    if (!sim || !ih) return 1;

    const int result = lua_gettop(L);
    int idx = 1;
    for (u32 eid : ih->selected()) {
        auto* entity = sim->entity_registry().find(eid);
        if (!entity || !entity->is_unit() || entity->destroyed()) continue;
        auto* unit = static_cast<sim::Unit*>(entity);
        if (unit->lua_table_ref() < 0) continue;

        lua_pushnumber(L, idx++);
        lua_rawgeti(L, LUA_REGISTRYINDEX, unit->lua_table_ref());
        lua_rawset(L, result);
    }
    return 1;
}

static int l_EulerToQuaternion(lua_State* L) {
    const f32 roll = static_cast<f32>(lua_tonumber(L, 1));
    const f32 pitch = static_cast<f32>(lua_tonumber(L, 2));
    const f32 yaw = static_cast<f32>(lua_tonumber(L, 3));
    const auto q = sim::euler_to_quat(yaw, pitch, roll);
    osc::lua::push_quaternion(L, q.x, q.y, q.z, q.w);
    return 1;
}

static int l_OrientFromDir(lua_State* L) {
    if (lua_gettop(L) != 1)
        return luaL_error(L, "OrientFromDir expects exactly one vector");
    luaL_checktype(L, 1, LUA_TTABLE);
    sim::Vector3 direction{};
    lua_rawgeti(L, 1, 1);
    direction.x = static_cast<f32>(luaL_checknumber(L, -1));
    lua_pop(L, 1);
    lua_rawgeti(L, 1, 2);
    direction.y = static_cast<f32>(luaL_checknumber(L, -1));
    lua_pop(L, 1);
    lua_rawgeti(L, 1, 3);
    direction.z = static_cast<f32>(luaL_checknumber(L, -1));
    lua_pop(L, 1);

    // Straight up and straight down work as well (exe 0x00511f80).
    const sim::Quaternion q = sim::orientation_facing(direction);
    osc::lua::push_quaternion(L, q.x, q.y, q.z, q.w);
    return 1;
}

// ====================================================================
// Vector math — engine-provided C++ globals
// ====================================================================

// x, y and z are 1, 2 and 3, for reading and writing.
static void push_vector_metatable(lua_State* L) {
    lua_pushstring(L, "osc_vector_mt");
    lua_gettable(L, LUA_REGISTRYINDEX);
    if (!lua_isnil(L, -1)) return; // already created
    lua_pop(L, 1); // pop nil

    lua_newtable(L); // the metatable

    lua_pushstring(L, "__index");
    lua_pushcfunction(L, [](lua_State* Ls) -> int {
        const char* key = lua_tostring(Ls, 2);
        if (key) {
            if (key[0] == 'x' && key[1] == '\0') { lua_rawgeti(Ls, 1, 1); return 1; }
            if (key[0] == 'y' && key[1] == '\0') { lua_rawgeti(Ls, 1, 2); return 1; }
            if (key[0] == 'z' && key[1] == '\0') { lua_rawgeti(Ls, 1, 3); return 1; }
        }
        lua_pushnil(Ls);
        return 1;
    });
    lua_rawset(L, -3);

    lua_pushstring(L, "__newindex");
    lua_pushcfunction(L, [](lua_State* Ls) -> int {
        const char* key = lua_tostring(Ls, 2);
        if (key) {
            if (key[0] == 'x' && key[1] == '\0') { lua_pushvalue(Ls, 3); lua_rawseti(Ls, 1, 1); return 0; }
            if (key[0] == 'y' && key[1] == '\0') { lua_pushvalue(Ls, 3); lua_rawseti(Ls, 1, 2); return 0; }
            if (key[0] == 'z' && key[1] == '\0') { lua_pushvalue(Ls, 3); lua_rawseti(Ls, 1, 3); return 0; }
        }
        lua_rawset(Ls, 1);
        return 0;
    });
    lua_rawset(L, -3);

    lua_pushstring(L, "osc_vector_mt");
    lua_pushvalue(L, -2);
    lua_settable(L, LUA_REGISTRYINDEX);
}

static void push_vec3(lua_State* L, f32 x, f32 y, f32 z) {
    lua_newtable(L);
    lua_pushnumber(L, 1); lua_pushnumber(L, x); lua_rawset(L, -3);
    lua_pushnumber(L, 2); lua_pushnumber(L, y); lua_rawset(L, -3);
    lua_pushnumber(L, 3); lua_pushnumber(L, z); lua_rawset(L, -3);
    push_vector_metatable(L);
    lua_setmetatable(L, -2);
}

static void read_vec3(lua_State* L, int idx, f32& x, f32& y, f32& z) {
    // nil counts as the origin, as in retail: the AI asks for the distance to a target it has
    // lost. lua_rawgeti would crash on it.
    x = y = z = 0.0f;
    if (!lua_istable(L, idx)) return;
    lua_rawgeti(L, idx, 1); x = static_cast<f32>(lua_tonumber(L, -1)); lua_pop(L, 1);
    lua_rawgeti(L, idx, 2); y = static_cast<f32>(lua_tonumber(L, -1)); lua_pop(L, 1);
    lua_rawgeti(L, idx, 3); z = static_cast<f32>(lua_tonumber(L, -1)); lua_pop(L, 1);
}

static int l_Vector(lua_State* L) {
    f32 x = static_cast<f32>(lua_tonumber(L, 1));
    f32 y = static_cast<f32>(lua_tonumber(L, 2));
    f32 z = static_cast<f32>(lua_tonumber(L, 3));
    push_vec3(L, x, y, z);
    return 1;
}

static int l_Vector2(lua_State* L) {
    f32 x = static_cast<f32>(lua_tonumber(L, 1));
    f32 y = static_cast<f32>(lua_tonumber(L, 2));
    lua_newtable(L);
    lua_pushnumber(L, 1); lua_pushnumber(L, x); lua_rawset(L, -3);
    lua_pushnumber(L, 2); lua_pushnumber(L, y); lua_rawset(L, -3);
    push_vector_metatable(L);
    lua_setmetatable(L, -2);
    return 1;
}

int l_VDist3(lua_State* L) {
    f32 ax, ay, az, bx, by, bz;
    read_vec3(L, 1, ax, ay, az);
    read_vec3(L, 2, bx, by, bz);
    f32 dx = bx - ax, dy = by - ay, dz = bz - az;
    lua_pushnumber(L, std::sqrt(dx*dx + dy*dy + dz*dz));
    return 1;
}

int l_VDist3Sq(lua_State* L) {
    f32 ax, ay, az, bx, by, bz;
    read_vec3(L, 1, ax, ay, az);
    read_vec3(L, 2, bx, by, bz);
    f32 dx = bx - ax, dy = by - ay, dz = bz - az;
    lua_pushnumber(L, dx*dx + dy*dy + dz*dz);
    return 1;
}

int l_VDist2(lua_State* L) {
    f32 x1 = static_cast<f32>(lua_tonumber(L, 1));
    f32 y1 = static_cast<f32>(lua_tonumber(L, 2));
    f32 x2 = static_cast<f32>(lua_tonumber(L, 3));
    f32 y2 = static_cast<f32>(lua_tonumber(L, 4));
    f32 dx = x2 - x1, dy = y2 - y1;
    lua_pushnumber(L, std::sqrt(dx*dx + dy*dy));
    return 1;
}

int l_VDist2Sq(lua_State* L) {
    f32 x1 = static_cast<f32>(lua_tonumber(L, 1));
    f32 y1 = static_cast<f32>(lua_tonumber(L, 2));
    f32 x2 = static_cast<f32>(lua_tonumber(L, 3));
    f32 y2 = static_cast<f32>(lua_tonumber(L, 4));
    f32 dx = x2 - x1, dy = y2 - y1;
    lua_pushnumber(L, dx*dx + dy*dy);
    return 1;
}

int l_VAdd(lua_State* L) {
    f32 ax, ay, az, bx, by, bz;
    read_vec3(L, 1, ax, ay, az);
    read_vec3(L, 2, bx, by, bz);
    push_vec3(L, ax+bx, ay+by, az+bz);
    return 1;
}

int l_VDiff(lua_State* L) {
    f32 ax, ay, az, bx, by, bz;
    read_vec3(L, 1, ax, ay, az);
    read_vec3(L, 2, bx, by, bz);
    push_vec3(L, ax-bx, ay-by, az-bz);
    return 1;
}

int l_VMult(lua_State* L) {
    f32 vx, vy, vz;
    read_vec3(L, 1, vx, vy, vz);
    f32 s = static_cast<f32>(lua_tonumber(L, 2));
    push_vec3(L, vx*s, vy*s, vz*s);
    return 1;
}

int l_VDot(lua_State* L) {
    f32 ax, ay, az, bx, by, bz;
    read_vec3(L, 1, ax, ay, az);
    read_vec3(L, 2, bx, by, bz);
    lua_pushnumber(L, ax*bx + ay*by + az*bz);
    return 1;
}

int l_VPerpDot(lua_State* L) {
    f32 ax, ay, az, bx, by, bz;
    read_vec3(L, 1, ax, ay, az);
    read_vec3(L, 2, bx, by, bz);
    lua_pushnumber(L, az * bx - ax * bz);
    return 1;
}

static int l_MATH_IRound(lua_State* L) {
    lua_pushnumber(L, std::round(lua_tonumber(L, 1)));
    return 1;
}

/// Between a and b (exe 0x004d8bd0). With three arguments s goes from 0 to 1, with five the
/// second and third are its range. Four give nil and other numbers an error. s is not limited.
int l_MATH_Lerp(lua_State* L) {
    const int argc = lua_gettop(L);
    if (argc < 3 || argc > 5) {
        return luaL_error(L, "MATH_Lerp expects between 3 and 5 arguments, "
                             "got %d", argc);
    }
    if (argc == 3) {
        const f64 s = lua_tonumber(L, 1);
        const f64 a = lua_tonumber(L, 2);
        const f64 b = lua_tonumber(L, 3);
        lua_pushnumber(L, a + (b - a) * s);
        return 1;
    }
    if (argc == 5) {
        const f64 s    = lua_tonumber(L, 1);
        const f64 smin = lua_tonumber(L, 2);
        const f64 smax = lua_tonumber(L, 3);
        const f64 a    = lua_tonumber(L, 4);
        const f64 b    = lua_tonumber(L, 5);
        lua_pushnumber(L, a + (b - a) * (s - smin) / (smax - smin));
        return 1;
    }
    lua_pushnil(L);   // argc == 4: retail's own fall-through
    return 1;
}

/// Random([[min,] max]), on the simulation's own generator (exe 0x007605a0). min is 1 if not
/// given, the arguments are truncated and never swapped; without arguments it is
/// SimRandom::unit().
static int l_Random(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim)
        return luaL_error(L, "Random() works in the simulation only");
    sim::SimRandom& rng = sim->sim_random();
    const int argc = lua_gettop(L);
    if (argc == 0) {
        lua_pushnumber(L, rng.unit());
        return 1;
    }
    const u32 lo = argc >= 2 ? static_cast<u32>(static_cast<i32>(
                                   luaL_checknumber(L, 1)))
                             : 1u;
    const u32 hi =
        static_cast<u32>(static_cast<i32>(luaL_checknumber(L, argc >= 2 ? 2 : 1)));
    lua_pushnumber(L, static_cast<i32>(lo + rng.below(hi + 1 - lo)));
    return 1;
}

void seed_session(sim::SimState& sim) {
    const char* source = "fixed default";
    if (sim.replay()) {
        source = "the recording";
    } else if (mp_net_state().transport_ready) {
        sim.set_seed(mp_net_state().seed);
        source = "LAN host";
    } else if (sim.seeded()) {
        source = "--seed";
    } else if (!renderer::is_headless() && !renderer::hidden_window()) {
        sim.set_seed(static_cast<u64>(
            std::chrono::steady_clock::now().time_since_epoch().count()));
        source = "clock";
    }
    spdlog::info("  Sim random seed {:#x} ({})", sim.sim_random().seed_value(),
                 source);
}

static int l_STR_GetTokens(lua_State* L) {
    const char* str = luaL_checkstring(L, 1);
    const char* delim = luaL_checkstring(L, 2);
    lua_newtable(L);
    int idx = 1;
    std::string s(str);
    std::string d(delim);
    size_t pos = 0;
    while ((pos = s.find(d)) != std::string::npos) {
        lua_pushnumber(L, idx++);
        lua_pushstring(L, s.substr(0, pos).c_str());
        lua_rawset(L, -3);
        s.erase(0, pos + d.length());
    }
    if (!s.empty()) {
        lua_pushnumber(L, idx);
        lua_pushstring(L, s.c_str());
        lua_rawset(L, -3);
    }
    return 1;
}

static int l_STR_itox(lua_State* L) {
    char buf[20];
    snprintf(buf, sizeof(buf), "%x", static_cast<unsigned>(lua_tonumber(L, 1)));
    lua_pushstring(L, buf);
    return 1;
}

static int l_STR_xtoi(lua_State* L) {
    const char* s = luaL_checkstring(L, 1);
    lua_pushnumber(L, static_cast<int>(std::strtoul(s, nullptr, 16)));
    return 1;
}

static int l_Trace(lua_State*) { return 0; }

static sim::Vector3 extract_position(lua_State* L, int idx,
                                     const char* binding);

// == Drawing for tests, and smaller functions ==

static int l_DrawCircle(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) return 0;
    const auto diameter = static_cast<f32>(luaL_checknumber(L, 2));
    sim->queue_debug_circle(extract_position(L, 1, "DrawCircle"),
                            diameter * 0.5f,
                            check_color_components(L, 3));
    return 0;
}

static int l_DrawLine(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) return 0;
    sim->queue_debug_line(extract_position(L, 1, "DrawLine"),
                          extract_position(L, 2, "DrawLine"),
                          check_color_components(L, 3));
    return 0;
}

static int l_DrawLinePop(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) return 0;
    const auto from = extract_position(L, 1, "DrawLinePop");
    const auto to = extract_position(L, 2, "DrawLinePop");
    const auto color = check_color_components(L, 3);
    sim->queue_debug_line(from, to, color);
    // A circle of radius 1 at the end, as in retail.
    sim->queue_debug_circle(to, 1.0f, color);
    return 0;
}

static int l_FlushIntelInRect(lua_State* L) {
    auto* sim = get_sim(L);
    if (sim) {
        sim->flush_intel_in_rect(static_cast<f32>(luaL_checknumber(L, 1)),
                                 static_cast<f32>(luaL_checknumber(L, 2)),
                                 static_cast<f32>(luaL_checknumber(L, 3)),
                                 static_cast<f32>(luaL_checknumber(L, 4)));
    }
    return 0;
}

static int l_CheatsEnabled(lua_State* L) {
    auto* sim = get_sim(L);
    lua_pushboolean(L, sim && sim->cheats_enabled());
    return 1;
}

static int l_IsBlip(lua_State* L) {
    bool is_blip = false;
    if (lua_istable(L, 1)) {
        lua_pushstring(L, "_c_blip");
        lua_rawget(L, 1);
        is_blip = !lua_isnil(L, -1);
        lua_pop(L, 1);
    }
    lua_pushboolean(L, is_blip);
    return 1;
}

static int l_SetArmyColorIndex(lua_State* L) {
    auto* sim = get_sim(L);
    const i32 army = resolve_army(L, 1, sim);
    const i32 index = static_cast<i32>(luaL_checknumber(L, 2));
    if (sim) {
        auto* brain = sim->get_army(army);
        if (brain) {
            // From 0 here, where the lobby counts from 1 (exe 0x00710a09).
            const auto color = sim::army_color(sim->game_colors().player, index + 1);
            if (!color) return luaL_error(L, "army color %d is not in the list", index + 1); // 0x004b988b
            brain->set_color(*color);
        }
    }
    return 0;
}

static int l_SubmitXMLArmyStats(lua_State* L) {
    auto* sim = get_sim(L);
    if (sim) sim->request_xml_army_stats_submission();
    return 0;
}

// ====================================================================
// Army / Alliance / Session — real implementations
// ====================================================================

sim::Alliance alliance_word(lua_State* L, int index) {
    constexpr sim::Alliance in_order[] = {sim::Alliance::Neutral, sim::Alliance::Ally,
                                          sim::Alliance::Enemy};
    return in_order[enum_word(L, index, "ALLIANCE_", {"Neutral", "Ally", "Enemy"})];
}

static int l_SetAlliance(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) return 0;
    i32 a1 = resolve_army(L, 1, sim);
    i32 a2 = resolve_army(L, 2, sim);
    sim->set_alliance(a1, a2, alliance_word(L, 3));
    return 0;
}

/// SetAllianceOneWay(army1, army2, <Neutral|Enemy|Ally>): only how army1 regards army2 (exe
/// 0x00710220).
static int l_SetAllianceOneWay(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) return 0;
    i32 a1 = resolve_army(L, 1, sim);
    i32 a2 = resolve_army(L, 2, sim);
    sim->set_alliance_one_way(a1, a2, alliance_word(L, 3));
    return 0;
}

static int l_IsAlly(lua_State* L) {
    auto* sim = get_sim(L);
    i32 a1 = resolve_army(L, 1, sim);
    i32 a2 = resolve_army(L, 2, sim);
    lua_pushboolean(L, sim && sim->is_ally(a1, a2));
    return 1;
}

static int l_IsEnemy(lua_State* L) {
    auto* sim = get_sim(L);
    i32 a1 = resolve_army(L, 1, sim);
    i32 a2 = resolve_army(L, 2, sim);
    lua_pushboolean(L, sim && sim->is_enemy(a1, a2));
    return 1;
}

static int l_IsNeutral(lua_State* L) {
    auto* sim = get_sim(L);
    i32 a1 = resolve_army(L, 1, sim);
    i32 a2 = resolve_army(L, 2, sim);
    lua_pushboolean(L, sim && sim->is_neutral(a1, a2));
    return 1;
}

static int l_SetArmyUnitCap(lua_State* L) {
    auto* sim = get_sim(L);
    i32 army = resolve_army(L, 1, sim);
    i32 cap = static_cast<i32>(luaL_checknumber(L, 2));
    if (sim) {
        auto* brain = sim->get_army(army);
        if (brain) brain->set_unit_cap(cap);
    }
    return 0;
}

static int l_GetArmyUnitCap(lua_State* L) {
    auto* sim = get_sim(L);
    i32 army = resolve_army(L, 1, sim);
    if (sim) {
        auto* brain = sim->get_army(army);
        if (brain) {
            lua_pushnumber(L, brain->unit_cap());
            return 1;
        }
    }
    lua_pushnumber(L, 1000);
    return 1;
}

// SetIgnoreArmyUnitCap(army, ignore) (exe 0x0070fb20). The scripts set it around the transfer
// of units.
int l_Sim_SetIgnoreArmyUnitCap(lua_State* L) {
    auto* sim = get_sim(L);
    i32 army = resolve_army(L, 1, sim);
    const bool ignore = lua_toboolean(L, 2) != 0;
    if (sim) {
        auto* brain = sim->get_army(army);
        if (brain) brain->set_ignore_unit_cap(ignore);
    }
    return 0;
}

static int l_GetArmyUnitCostTotal(lua_State* L) {
    auto* sim = get_sim(L);
    i32 army = resolve_army(L, 1, sim);
    if (sim) {
        auto* brain = sim->get_army(army);
        if (brain) {
            lua_pushnumber(L, brain->army_cap_cost_total(sim->entity_registry()));
            return 1;
        }
    }
    lua_pushnumber(L, 0);
    return 1;
}

// SetArmyOutOfGame(army): how the scripts tell the engine that an army is finished, never the
// other way round. ArmyIsOutOfGame reads it.
static int l_SetArmyOutOfGame(lua_State* L) {
    auto* sim = get_sim(L);
    i32 army = resolve_army(L, 1, sim);
    if (sim) {
        auto* brain = sim->get_army(army);
        if (brain) brain->set_out_of_game();
    }
    return 0;
}

// SetIgnorePlayableRect(army, flag)
static int l_SetIgnorePlayableRect(lua_State* L) {
    auto* sim = get_sim(L);
    auto* brain = sim ? sim->get_army(resolve_army(L, 1, sim)) : nullptr;
    if (brain) brain->set_ignores_playable_rect(lua_toboolean(L, 2) != 0);
    return 0;
}

static int l_SetArmyEconomy(lua_State* L) {
    auto* sim = get_sim(L);
    i32 army = resolve_army(L, 1, sim);
    f64 mass = luaL_checknumber(L, 2);
    f64 energy = luaL_checknumber(L, 3);
    if (sim) {
        auto* brain = sim->get_army(army);
        if (brain) brain->set_stored_resources(mass, energy);
    }
    return 0;
}

static int l_SetArmyColor(lua_State* L) {
    auto* sim = get_sim(L);
    i32 army = resolve_army(L, 1, sim);
    u8 r = static_cast<u8>(luaL_checknumber(L, 2));
    u8 g = static_cast<u8>(luaL_checknumber(L, 3));
    u8 b = static_cast<u8>(luaL_checknumber(L, 4));
    if (sim) {
        auto* brain = sim->get_army(army);
        if (brain) brain->set_color({r, g, b});
    }
    return 0;
}

// InitializeArmyAI(armyName): gives the brain's table its class and calls OnCreateHuman or
// OnCreateAI.
static int l_InitializeArmyAI(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    auto* sim = get_sim(L);
    if (!sim) return 0;

    auto* brain_obj = sim->get_army_by_name(name);
    if (!brain_obj || brain_obj->lua_table_ref() < 0) {
        spdlog::warn("InitializeArmyAI: no brain for '{}'", name);
        return 0;
    }

    lua_rawgeti(L, LUA_REGISTRYINDEX, brain_obj->lua_table_ref());
    int brain_idx = lua_gettop(L);

    // From ScenarioInfo.ArmySetup[name].Human.
    bool is_human = true;
    bool human_found = false;
    lua_pushstring(L, "ScenarioInfo");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (lua_istable(L, -1)) {
        lua_pushstring(L, "ArmySetup");
        lua_gettable(L, -2);
        if (lua_istable(L, -1)) {
            lua_pushstring(L, name);
            lua_gettable(L, -2);
            if (lua_istable(L, -1)) {
                lua_pushstring(L, "Human");
                lua_gettable(L, -2);
                if (!lua_isnil(L, -1)) {
                    is_human = lua_toboolean(L, -1) != 0;
                    human_found = true;
                }
                lua_pop(L, 1); // Human
            }
            lua_pop(L, 1); // info
        }
        lua_pop(L, 1); // ArmySetup
    }
    lua_pop(L, 1); // ScenarioInfo
    if (!human_found) {
        // Said, because an AI would become a human without a word otherwise.
        spdlog::warn("InitializeArmyAI: ScenarioInfo.ArmySetup['{}'].Human "
                     "missing — defaulting to human", name);
    }

    // The brain of an AI may have its class already.
    const char* method = is_human ? "OnCreateHuman" : "OnCreateAI";
    lua_pushstring(L, method);
    lua_gettable(L, brain_idx);
    bool has_method = lua_isfunction(L, -1);
    lua_pop(L, 1);

    if (!has_method) {
        // The class out of aibrain.lua.
        lua_getglobal(L, "import");
        lua_pushstring(L, "/lua/aibrain.lua");
        if (lua_pcall(L, 1, 1, 0) != 0) {
            const char* err = lua_tostring(L, -1);
            spdlog::warn("InitializeArmyAI: aibrain.lua import failed: {}",
                         err ? err : "?");
            lua_pop(L, 2); // error + brain
            return 0;
        }
        lua_pushstring(L, "AIBrain");
        lua_gettable(L, -2);
        if (lua_istable(L, -1)) {
            // The class has the engine's methods as well.
            lua_setmetatable(L, brain_idx);
        } else {
            spdlog::warn("InitializeArmyAI: AIBrain class not found in module");
            lua_pop(L, 1);
        }
        lua_pop(L, 1); // module_table
    }

    lua_pushstring(L, method);
    lua_gettable(L, brain_idx);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, brain_idx); // self
        // From SetArmyPlans.
        lua_pushstring(L, "PlanName");
        lua_gettable(L, brain_idx);
        if (!lua_isstring(L, -1)) {
            lua_pop(L, 1);
            lua_pushstring(L, "");
        }
        if (lua_pcall(L, 2, 0, 0) != 0) {
            const char* err = lua_tostring(L, -1);
            spdlog::warn("InitializeArmyAI: {}('{}') failed: {}",
                         method, name, err ? err : "?");
            lua_pop(L, 1);
        } else {
            spdlog::info("InitializeArmyAI: {} for '{}'", method, name);
        }
    } else {
        lua_pop(L, 1);
        spdlog::warn("InitializeArmyAI: {} not available for '{}'", method,
                     name);
    }

    lua_pop(L, 1); // brain
    return 0;
}

/// SetArmyFactionIndex(army, faction): from 0 (exe 0x00710b63), though the brain's
/// GetFactionIndex answers from 1 (0x0058cda4).
static int l_SetArmyFactionIndex(lua_State* L) {
    auto* sim = get_sim(L);
    const i32 army = resolve_army(L, 1, sim);
    const i32 faction = static_cast<i32>(luaL_checknumber(L, 2));
    if (auto* brain = sim ? sim->get_army(army) : nullptr) brain->set_faction(faction + 1);
    return 0;
}

// SetArmyAIPersonality(army, personality): nothing for an empty text. "Human" makes the army a
// person's, any other word a computer's (exe 0x00710cd0, 0x0084980e).
static int l_SetArmyAIPersonality(lua_State* L) {
    auto* sim = get_sim(L);
    const i32 army = resolve_army(L, 1, sim);
    const std::string personality = luaL_checkstring(L, 2);
    auto* brain = sim ? sim->get_army(army) : nullptr;
    if (!brain || personality.empty()) return 0;
    const bool human = same_word(personality.c_str(), "Human");
    brain->set_human(human);
    brain->set_ai_personality(human ? std::string() : personality);
    return 0;
}

/// SetArmyShowScore(army, shown): whether the lists of the score have a row for it.
static int l_SetArmyShowScore(lua_State* L) {
    auto* sim = get_sim(L);
    const i32 army = resolve_army(L, 1, sim);
    if (auto* brain = sim ? sim->get_army(army) : nullptr)
        brain->set_shows_score(lua_toboolean(L, 2) != 0);
    return 0;
}

// SetArmyPlans(armyName, plan): kept in the brain's table for InitializeArmyAI.
static int l_SetArmyPlans(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    const char* plans = lua_isstring(L, 2) ? lua_tostring(L, 2) : nullptr;
    auto* sim = get_sim(L);
    if (!sim) return 0;

    auto* brain = sim->get_army_by_name(name);
    if (!brain || brain->lua_table_ref() < 0) return 0;

    lua_rawgeti(L, LUA_REGISTRYINDEX, brain->lua_table_ref());
    lua_pushstring(L, "PlanName");
    if (plans) {
        lua_pushstring(L, plans);
    } else {
        lua_pushstring(L, "");
    }
    lua_rawset(L, -3);
    lua_pop(L, 1); // pop brain table
    return 0;
}

/// SetArmyStart(army, x, z). The height is that of the ground or the water there.
static int l_SetArmyStart(lua_State* L) {
    auto* sim = get_sim(L);
    i32 army = resolve_army(L, 1, sim);
    f32 x = static_cast<f32>(luaL_checknumber(L, 2));
    f32 z = static_cast<f32>(luaL_checknumber(L, 3));
    if (sim) {
        auto* brain = sim->get_army(army);
        if (brain) {
            const f32 y = sim->terrain()
                              ? sim->terrain()->get_surface_height(x, z)
                              : 0.0f;
            brain->set_start_position({x, y, z});
        }
    }
    return 0;
}

/// GenerateArmyStart(army): a place by chance in the middle 80 % of the map (exe 0x00706730),
/// for an army without a marker, which civilians are. Two draws of the simulation's generator.
static int l_GenerateArmyStart(lua_State* L) {
    auto* sim = get_sim(L);
    i32 army = resolve_army(L, 1, sim);
    if (!sim) return 0;
    auto* brain = sim->get_army(army);
    if (!brain) return 0;

    // 0.8 / 2^32 and 0.1, retail's numbers.
    constexpr f32 kScale = 0.8f / 4294967296.0f;
    constexpr f32 kBias = 0.1f;
    const f32 r1 = static_cast<f32>(sim->sim_rand()) * kScale + kBias;
    const f32 r2 = static_cast<f32>(sim->sim_rand()) * kScale + kBias;

    // The map's extent in ogrids.
    const f32 w = sim->terrain()
                      ? static_cast<f32>(sim->terrain()->map_width()) : 0.0f;
    const f32 d = sim->terrain()
                      ? static_cast<f32>(sim->terrain()->map_height()) : 0.0f;
    const f32 x = r1 * w;
    const f32 z = r2 * d;
    // The height is that of the ground or the water, as in SetArmyStart.
    const f32 y = sim->terrain() ? sim->terrain()->get_surface_height(x, z)
                                 : 0.0f;
    brain->set_start_position({x, y, z});
    return 0;
}

static int l_SessionIsActive(lua_State* L) {
    lua_pushstring(L, "osc_session_active");
    lua_rawget(L, LUA_REGISTRYINDEX);
    bool active = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    lua_pushboolean(L, active);
    return 1;
}

// SessionIsMultiplayer(): a network match is attached.
static int l_sim_SessionIsMultiplayer(lua_State* L) {
    auto* sim = get_sim(L);
    lua_pushboolean(L, sim && sim->multiplayer() ? 1 : 0);
    return 1;
}

// SessionIsReplay(): only FAF has it here (FA-Binary-Patches, section/SimIsReplay.cpp).
static int l_sim_SessionIsReplay(lua_State* L) {
    const auto* sim = get_sim(L);
    lua_pushboolean(L, sim && sim->replay());
    return 1;
}

static int l_SessionGetScenarioInfo(lua_State* L) {
    lua_getglobal(L, "ScenarioInfo");
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
    }
    return 1;
}

static int l_ShouldCreateInitialArmyUnits(lua_State* L) {
    lua_pushboolean(L, 1);
    return 1;
}

// ====================================================================
// Orders / Commands
// ====================================================================

// A position argument, by number or by name. (0, 0, 0) for a table that is neither, and the log
// says so.
static sim::Vector3 extract_position(lua_State* L, int idx,
                                     const char* binding = nullptr) {
    sim::Vector3 pos;
    if (!lua_istable(L, idx)) return pos;
    int matched = 0;
    auto component = [&](int n, f32& out) {
        lua_pushnumber(L, n);
        lua_gettable(L, idx);
        if (lua_isnumber(L, -1)) {
            out = static_cast<f32>(lua_tonumber(L, -1));
            ++matched;
        }
        lua_pop(L, 1);
    };
    component(1, pos.x);
    component(2, pos.y);
    component(3, pos.z);
    if (matched == 0 && binding && table_has_entries(L, idx))
        warn_unreadable_table(binding, idx, "a position: [1],[2],[3] or x/y/z");
    return pos;
}

// -- The units in a table --
// Every handle is looked up in the registry before it is used, because a script's table may be
// older than its unit, or not a unit's at all.
static UnitHandleCensus g_unit_handle_census;
UnitHandleCensus unit_handle_census() { return g_unit_handle_census; }
void reset_unit_handle_census() { g_unit_handle_census = {}; }

static std::vector<u32> collect_unit_ids(lua_State* L, int table_idx) {
    // The entries 1 to the count, each unit once and by ascending id, as in retail (exe
    // 0x006f58c0). Other keys do not count: a unit's own table has fields that are units.
    std::vector<u32> ids;
    if (!lua_istable(L, table_idx)) return ids;
    if (table_idx < 0 && table_idx > LUA_REGISTRYINDEX)
        table_idx = lua_gettop(L) + table_idx + 1;
    const int count = retail_unit_set_extent(L, table_idx);
    for (int i = 0; i < count; ++i) {
        lua_rawgeti(L, table_idx, i + 1);
        if (lua_isnil(L, -1)) {
            // Retail raises an error at a gap. Ours gives the order to nobody, because an error
            // here would jump past the callers' destructors.
            lua_pop(L, 1);
            return {};
        }
        g_unit_handle_census.entries++;
        if (lua_istable(L, -1)) {
            const int elem = lua_gettop(L);
            lua_pushstring(L, "_c_object");
            lua_rawget(L, elem);
            const bool claims = lua_touserdata(L, -1) != nullptr;
            lua_pop(L, 1); // _c_object
            const auto* e = check_entity(L, elem);
            if (claims) {
                auto& census = g_unit_handle_census;
                census.handles++;
                if (handle_entity_id(L, elem) != 0) {
                    if (!e) census.mismatched++;
                } else {
                    // Without an id: found by its address.
                    census.unnamed++;
                    if (e) {
                        census.by_scan++;
                    } else {
                        census.foreign++;
                        if (std::getenv("OSC_ISSUE_HANDLE_TRACE") &&
                            census.foreign <= 5) {
                            std::string keys;
                            lua_pushnil(L);
                            while (lua_next(L, elem) != 0) {
                                if (lua_isstring(L, -2))
                                    keys += std::string(lua_tostring(L, -2)) + " ";
                                lua_pop(L, 1);
                            }
                            spdlog::warn("[issue-handle] _c_object that is not a "
                                         "registered entity, keys: {}", keys);
                        }
                    }
                }
            }
            // Only the killed are left out (exe 0x006f58c0).
            if (e && e->is_unit() && !e->is_killed()) {
                g_unit_handle_census.accepted++;
                ids.push_back(e->entity_id());
            }
        }
        lua_pop(L, 1); // numbered receiver
    }
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    return ids;
}

// Gives an order to the units of a table. It goes behind the others: every Issue* function of
// retail passes "do not clear" (exe 0x006f7d40), and a script that wants an empty list says
// IssueClearCommands first. Most of them give it only to the units that have the order's cap
// (0x006f5770), and Move, Guard, Patrol and Ferry not to a factory that stands still: what it
// hands to its products is a list of its own.
static void route_units_command(lua_State* L, int table_idx,
                                const sim::UnitCommand& cmd,
                                std::string_view cap = {}) {
    auto* sim = get_sim(L);
    if (!sim) return;
    auto ids = collect_unit_ids(L, table_idx);
    const bool for_products = cap == "RULEUCC_Move" || cap == "RULEUCC_Guard" ||
                              cap == "RULEUCC_Patrol" || cap == "RULEUCC_Ferry";
    if (!cap.empty())
        std::erase_if(ids, [&](u32 id) {
            const auto& u = static_cast<const sim::Unit&>(*sim->entity_registry().find(id));
            return !u.has_command_cap(std::string(cap)) ||
                   (for_products && u.has_category("FACTORY") && !u.is_mobile());
        });
    if (!ids.empty()) sim->route_command(ids, cmd, /*clear_existing=*/false);
}

/// The few that answer with the command, for IsCommandDone.
static int issue_and_return(lua_State* L, sim::UnitCommand& cmd, std::string_view cap = {}) {
    auto* sim = get_sim(L);
    cmd.command_id = sim ? sim->next_command_id() : 0;
    route_units_command(L, 1, cmd, cap);
    lua_pushnumber(L, static_cast<lua_Number>(cmd.command_id));
    return 1;
}

/// The factories among the units that have a cap (0x006f5830).
static std::vector<u32> factory_ids(lua_State* L, int table_idx, const char* cap) {
    auto* sim = get_sim(L);
    if (!sim) return {};
    auto ids = collect_unit_ids(L, table_idx);
    std::erase_if(ids, [&](u32 id) {
        const auto& u = static_cast<const sim::Unit&>(*sim->entity_registry().find(id));
        return !u.has_category("FACTORY") || !u.has_command_cap(cap);
    });
    return ids;
}

/// An order's target: an entity, or a place on the ground (0x006f59e0). False for
/// neither, and for an entity that is gone.
static bool read_order_target(lua_State* L, int idx, const char* binding,
                              sim::UnitCommand& cmd) {
    if (!lua_istable(L, idx)) return false;
    lua_pushstring(L, "_c_object");
    lua_rawget(L, idx);
    const bool object = !lua_isnil(L, -1);
    lua_pop(L, 1);
    if (!object) {
        cmd.target_pos = extract_position(L, idx, binding);
        return true;
    }
    const auto* target = check_entity(L, idx);
    if (!target) return false;
    cmd.target_id = target->entity_id();
    cmd.target_pos = target->position();
    return true;
}

/// Where to go: a place, or where a unit is now (exe 0x006f9266 and others). FAF's Fatboy sends
/// those it has built at a unit.
static bool read_order_place(lua_State* L, int idx, const char* binding, sim::UnitCommand& cmd) {
    if (!read_order_target(L, idx, binding, cmd)) return false;
    cmd.target_id = 0;
    return true;
}

// IssueMove(units, position) -> the number of the command, for IsCommandDone: a factory waits
// that way until its product has rolled off.
static int l_IssueMove(lua_State* L) {
    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::Move;
    if (!read_order_place(L, 2, "IssueMove", cmd)) return 0;
    return issue_and_return(L, cmd, "RULEUCC_Move");
}

// IsCommandDone(command) -> bool: no unit has it any more. An unknown number is done, or
// whoever waits for it would wait for ever.
static int l_IsCommandDone(lua_State* L) {
    auto* sim = get_sim(L);
    const auto cmd_id = static_cast<u32>(luaL_optnumber(L, 1, 0));
    if (!sim || cmd_id == 0) {
        lua_pushboolean(L, 1);
        return 1;
    }
    bool still_queued = false;
    sim->entity_registry().for_each_unit([&](const sim::Entity& e) {
        if (still_queued || !e.is_unit()) return;
        const auto& queue = static_cast<const sim::Unit&>(e).command_queue();
        for (const auto& cmd : queue) {
            if (cmd.command_id == cmd_id) {
                still_queued = true;
                return;
            }
        }
    });
    lua_pushboolean(L, still_queued ? 0 : 1);
    return 1;
}

// IssueAggressiveMove(units, position)
static int l_IssueAggressiveMove(lua_State* L) {
    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::AggressiveMove;
    if (!read_order_place(L, 2, "IssueAggressiveMove", cmd)) return 0;
    return issue_and_return(L, cmd, "RULEUCC_Move");
}

// IssueStop(units): behind the others like any order (0x006f85c0). A script that wants the unit
// to stop now says IssueClearCommands as well.
// For the log: which script stopped it.
static void log_stop_source(lua_State* L, const char* which) {
    lua_Debug ar;
    for (int level = 1; level <= 3; ++level) {
        if (!lua_getstack(L, level, &ar)) break;
        lua_getinfo(L, "Sl", &ar);
        if (ar.source && ar.currentline > 0) {
            spdlog::debug("[stop-src] {} from {}:{}", which, ar.source,
                          ar.currentline);
            return;
        }
    }
}

static int l_IssueStop(lua_State* L) {
    log_stop_source(L, "IssueStop");
    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::Stop;
    cmd.source = "IssueStop";
    route_units_command(L, 1, cmd);
    return 0;
}

// IssueClearCommands(units): empties the lists, and nothing else.
static int l_IssueClearCommands(lua_State* L) {
    log_stop_source(L, "IssueClearCommands");
    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::Stop;
    cmd.source = "IssueClearCommands";
    cmd.only_clears = true;
    route_units_command(L, 1, cmd);
    return 0;
}

// IssueAttack(units, target)
static int l_IssueAttack(lua_State* L) {
    // An entity or a place.
    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::Attack;
    if (!read_order_target(L, 2, "IssueAttack", cmd)) return 0;
    return issue_and_return(L, cmd, "RULEUCC_Attack");
}

// IssueGuard(units, entity or position)
static int l_IssueGuard(lua_State* L) {
    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::Guard;
    if (read_order_target(L, 2, "IssueGuard", cmd))
        route_units_command(L, 1, cmd, "RULEUCC_Guard");
    return 0;
}

// IssueFactoryAssist(factories, factory): one works through the list of the other. Only for
// factories, which IssueGuard does not take (0x006f5830).
static int l_IssueFactoryAssist(lua_State* L) {
    auto* sim = get_sim(L);
    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::Guard;
    if (!sim || !read_order_target(L, 2, "IssueFactoryAssist", cmd) || cmd.target_id == 0)
        return 0;
    const auto ids = factory_ids(L, 1, "RULEUCC_Guard");
    if (!ids.empty()) sim->route_command(ids, cmd, /*clear_existing=*/false);
    return 0;
}

static int l_IssueRepair(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) return 0;

    auto* target = check_entity(L, 2);
    if (!target || !target->is_unit()) return 0;

    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::Repair;
    cmd.target_id = target->entity_id();
    cmd.target_pos = target->position();
    route_units_command(L, 1, cmd, "RULEUCC_Repair");
    return 0;
}

static int l_IssueCapture(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) return 0;

    auto* target = check_entity(L, 2);
    if (!target || !target->is_unit()) return 0;

    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::Capture;
    cmd.target_id = target->entity_id();
    cmd.target_pos = target->position();
    route_units_command(L, 1, cmd, "RULEUCC_Capture");
    return 0;
}

static int l_IssueDive(lua_State* L) {
    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::Dive;
    return issue_and_return(L, cmd);
}

// == ChangeUnitArmy (Moho 0x10315c00) ==
// A unit does not change its army. A new one is made for the other army, a few things are
// copied, the cargo is handed over, and the old one is destroyed. The new one is returned, and
// the scripts restore the rest on it.
// Copied are the blueprint, place and rotation, layer, health as a number and the name. Not
// copied are the highest health, veterancy, orders, enhancements, fuel, shield, ammunition and
// the like, and a unit that was not finished is finished afterwards. The new unit has a table
// of its own and runs OnCreate. OnGiven is called by the scripts and not from here.

/// Retail refuses a commander in two places. The first is the unit itself (exe 0x00762da4); FAF
/// has patched this one out (0x0075b816), so the caller asks the profile. The second is a
/// commander among what is attached to it (exe 0x00762e4f, FAF 0x0075b8bf), and that holds in
/// both games.
static bool unit_is_command(const sim::Unit& u) {
    return u.has_category("COMMAND");
}

/// Only what is attached to the unit itself, not deeper.
static bool attached_carries_command(const sim::Unit& u,
                                     sim::EntityRegistry& reg) {
    auto attached_is_command = [&reg](u32 id) {
        auto* e = reg.find(id);
        return e && !e->destroyed() && e->is_unit() &&
               static_cast<sim::Unit*>(e)->has_category("COMMAND");
    };
    for (u32 cid : u.cargo_ids())
        if (attached_is_command(cid)) return true;
    for (const auto& child : u.children())
        if (attached_is_command(child.entity_id)) return true;
    return false;
}

/// Who goes along when a transport changes hands: what lives and can move.
static std::vector<sim::Unit*> passengers(const sim::Unit& transport, const sim::EntityRegistry& reg) {
    std::vector<sim::Unit*> out;
    for (u32 id : transport.cargo_ids()) {
        auto* e = reg.find(id);
        if (e && e->is_unit() && !e->destroyed() && !e->is_killed() &&
            static_cast<sim::Unit*>(e)->has_category("MOBILE"))
            out.push_back(static_cast<sim::Unit*>(e));
    }
    return out;
}

/// What a unit takes of the unit cap with everybody aboard.
static f32 cap_cost_loaded(lua_State* L, const sim::SimState& sim, const sim::Unit& unit) {
    f32 cost = cap_cost_of(L, sim, unit.blueprint_id());
    for (const sim::Unit* p : passengers(unit, sim.entity_registry())) cost += cap_cost_loaded(L, sim, *p);
    return cost;
}

/// The transfer itself (exe 0x0074dc40), for a unit that may go. Returns the new
/// unit's entity id and leaves its Lua table on top of the stack.
static u32 hand_over(lua_State* L, sim::SimState& sim, sim::Unit& old_unit, int to_army) {
    auto& reg = sim.entity_registry();
    // The cargo goes first. The old transport hears nothing of it; the new one hears
    // OnTransportAttach.
    struct Passenger { u32 id; bool stored; };
    std::vector<Passenger> aboard;
    for (sim::Unit* cu : passengers(old_unit, reg)) {
        if (cu->destroyed()) continue; // by a script since
        const bool stored = cu->storage_engaged();
        if (stored) { // it has its own layer again (0x0074ddb3)
            cu->leave_storage(old_unit, L);
            cu->drop_from_transport(reg, L);
        } else {
            old_unit.remove_cargo(cu->entity_id());
            cu->set_transport_id(0);
            cu->set_unit_state("Attached", false);
        }
        if (const u32 nid = hand_over(L, sim, *cu, to_army)) {
            aboard.push_back({nid, stored});
            lua_pop(L, 1); // the cargo clone's table
        }
    }

    const std::string bp_id = old_unit.blueprint_id();
    const auto pos = old_unit.position();
    const auto rot = old_unit.orientation();
    const std::string layer = old_unit.layer();
    const f32 health = old_unit.health();
    const std::string custom_name = old_unit.custom_name();
    const u32 old_id = old_unit.entity_id();
    const int from_army = old_unit.army();

    const u32 new_id = create_unit_core(L, bp_id.c_str(), to_army, pos.x, pos.y, pos.z, /*being_built=*/false);
    if (new_id == 0) return 0;
    const int tbl = lua_gettop(L);
    auto* nu = static_cast<sim::Unit*>(reg.find(new_id));
    if (!nu) { lua_pop(L, 1); return 0; } // cannot happen; not worth a crash

    // Exactly where it was, before any script sees it.
    nu->set_position(pos);
    nu->set_orientation(rot);
    nu->snap_sim_position();
    nu->start_on_layer(layer);
    lua_pushstring(L, "Layer");
    lua_pushstring(L, layer.c_str());
    lua_rawset(L, tbl);

    if (!custom_name.empty()) nu->set_custom_name(custom_name);

    finish_complete_unit(L, &sim, tbl, new_id, to_army);

    // As a number, once the unit has its full health (exe 0x0074e184), and never more than the
    // new one can have.
    nu->set_health(std::min(health, nu->max_health()), L);

    for (const Passenger& p : aboard) {
        auto* e = reg.find(p.id);
        if (!e || e->destroyed() || !e->is_unit()) continue;
        auto* unit = static_cast<sim::Unit*>(e);
        unit->attach_to_transport(nu, reg, L, p.stored);
        if (!unit->is_loaded()) unit->drop_from_transport(reg, L);
    }

    spdlog::info("ChangeUnitArmy: {} #{} (army {}) -> #{} (army {})",
                 bp_id, old_id, from_army, new_id, to_army);

    osc::lua::retire_entity_for_transfer(L, old_unit);
    return new_id; // clone's Lua table left on the stack
}

/// A unit changes hands with all it carries, or nothing does. As hand_over; 0 when
/// it is refused.
static u32 transfer_unit_core(lua_State* L, sim::Unit& old_unit, int to_army,
                              bool allow_command) {
    auto* sim = get_sim(L);
    if (!sim) return 0;
    if (old_unit.destroyed() || old_unit.is_killed()) return 0;
    if (to_army < 0 || to_army >= static_cast<int>(sim->army_count()))
        return 0;
    auto& reg = sim->entity_registry();
    // The first refusal, which FAF has patched out.
    if (!allow_command && unit_is_command(old_unit)) {
        spdlog::debug("ChangeUnitArmy: refusing COMMAND unit #{}",
                      old_unit.entity_id());
        return 0;
    }
    // The second, which holds in both games.
    if (attached_carries_command(old_unit, reg)) {
        spdlog::debug("ChangeUnitArmy: refusing #{} — it carries a COMMAND "
                      "unit", old_unit.entity_id());
        return 0;
    }

    // Room for all of them, or nothing changes hands and everybody stays aboard. Ours: the exe
    // takes the cargo off first and asks for each on its own (0x0074ddb3, 0x0074df47), and for
    // the transport last (0x0074e0bf). Who does not fit is then set down where the transport
    // is, over water too, and no script hears of it.
    if (!sim->get_army(to_army)->has_room_for(cap_cost_loaded(L, *sim, old_unit), reg)) {
        // The army that was to have it hears (exe 0x0074e0c6, Moho 0x10316418).
        call_brain(L, *sim->get_army(to_army), "OnFailedUnitTransfer");
        return 0;
    }
    return hand_over(L, *sim, old_unit, to_army);
}

sim::Unit* transfer_unit_to_army(lua_State* L, sim::Unit& unit, int to_army,
                                 bool allow_command) {
    u32 id = transfer_unit_core(L, unit, to_army, allow_command);
    if (id == 0) return nullptr;
    lua_pop(L, 1); // C++ callers have no use for the Lua table
    auto* sim = get_sim(L);
    auto* e = sim ? sim->entity_registry().find(id) : nullptr;
    return (e && e->is_unit()) ? static_cast<sim::Unit*>(e) : nullptr;
}

sim::Unit* create_unit(lua_State* L, const char* blueprint, int army, float x, float y, float z) {
    auto* sim = get_sim(L);
    auto* store = sim ? sim->blueprint_store() : nullptr;
    std::string id = blueprint;
    std::transform(id.begin(), id.end(), id.begin(), [](unsigned char c) { return std::tolower(c); });
    if (!store || !store->find(id)) return nullptr;
    const int top = lua_gettop(L);
    const u32 made = room_for_unit(L, army, id, /*tell=*/true)
        ? create_unit_core(L, id.c_str(), army, x, y, z, /*being_built=*/false)
        : 0;
    if (made != 0) finish_complete_unit(L, sim, lua_gettop(L), made, army);
    lua_settop(L, top);
    auto* e = made ? sim->entity_registry().find(made) : nullptr;
    return e && !e->destroyed() ? static_cast<sim::Unit*>(e) : nullptr;
}

bool kill_entity_through_lua(lua_State* L, sim::Entity& entity,
                             sim::Entity* instigator,
                             const char* damage_type) {
    if (!L || entity.gone() || entity.is_killed()) return false;

    // Without a script there is no death to play, but the entity has to leave the registry
    // properly all the same.
    const int ref = entity.lua_table_ref();
    if (ref < 0) {
        entity.mark_killed();
        if (entity.is_unit()) {
            auto* sim = get_sim(L);
            if (sim) {
                static_cast<sim::Unit&>(entity).destroy_through_lua(
                    L, sim->entity_registry());
                return true;
            }
        }
        return false;
    }

    const int base = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    lua_pushstring(L, "Kill");
    lua_gettable(L, -2);
    if (!lua_isfunction(L, -1)) {
        // Every entity has a Kill, so this is a fault.
        lua_settop(L, base);
        return false;
    }
    lua_pushvalue(L, -2);                              // self
    if (instigator && instigator->lua_table_ref() >= 0)
        lua_rawgeti(L, LUA_REGISTRYINDEX, instigator->lua_table_ref());
    else
        lua_pushnil(L);
    lua_pushstring(L, damage_type ? damage_type : "Normal");
    lua_pushnumber(L, 0.0);                            // overkill ratio
    if (lua_pcall(L, 4, 0, 0) != 0) {
        spdlog::warn("Kill error on entity #{}: {}", entity.entity_id(),
                     lua_tostring(L, -1));
        lua_settop(L, base);
        return false;
    }
    lua_settop(L, base);
    return entity.is_killed(); // its script may have said no
}

static int l_ChangeUnitArmy(lua_State* L) {
    auto* unit = check_unit(L, 1);
    if (!unit) { lua_pushnil(L); return 1; }

    const int to_army_lua = static_cast<int>(luaL_checknumber(L, 2));
    // Two arguments, as retail has it. FAF's program lets a commander go, and its scripts
    // forbid it in front of that; ours does what the engine does.
    const bool allow_command = faf_command_units_transferable();

    if (transfer_unit_core(L, *unit, to_army_lua - 1, allow_command) == 0) {
        lua_pushnil(L);
        return 1;
    }
    return 1; // the NEW unit's table, left on the stack by the transfer
}

static int l_IssueUpgrade(lua_State* L) {
    const char* bp_id = luaL_checkstring(L, 2);

    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::Upgrade;
    cmd.blueprint_id = bp_id;
    route_units_command(L, 1, cmd);
    return 0;
}

// NotifyUpgrade(from, to), which a building calls when what it became is finished.
static int l_NotifyUpgrade(lua_State* L) {
    auto* from = check_unit(L, 1);
    auto* to = check_unit(L, 2);
    if (!from || from->is_killed())
        return luaL_error(L, "NotifyUpgrade: the unit that was upgraded is gone");
    if (!to || to->is_killed())
        return luaL_error(L, "NotifyUpgrade: the unit it became is gone");
    if (auto* sim = get_sim(L)) from->hand_over_to(*to, *sim, L);
    return 0;
}

// IssueBuildMobile(units, position, blueprint, {} [, all]). The nearest of the units that can
// build it gets the order (0x006fc800); in FAF every unit when the last argument is true.
static int l_IssueBuildMobile(lua_State* L) {
    const bool all = lua_toboolean(L, 5) != 0;
    auto* sim = get_sim(L);
    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::BuildMobile;
    cmd.target_pos = extract_position(L, 2, "IssueBuildMobile");
    cmd.blueprint_id = luaL_checkstring(L, 3);
    if (!sim) return 0;
    auto ids = collect_unit_ids(L, 1);
    u32 nearest = 0;
    f32 least = 0;
    for (u32 id : ids) {
        const auto& u = static_cast<const sim::Unit&>(*sim->entity_registry().find(id));
        if (!unit_can_build(L, u, cmd.blueprint_id.c_str())) continue;
        const auto& p = u.position();
        const f32 x = p.x - cmd.target_pos.x, y = p.y - cmd.target_pos.y,
                  z = p.z - cmd.target_pos.z;
        const f32 away = x * x + y * y + z * z;
        if (nearest != 0 && away >= least) continue;
        nearest = id;
        least = away;
    }
    if (nearest == 0) return 0;
    if (!all) ids = {nearest};
    sim->route_command(ids, cmd, /*clear_existing=*/false);
    return 0;
}

static int l_IssueBuildFactory(lua_State* L) {
    const char* bp_id = luaL_checkstring(L, 2);
    int count = lua_isnumber(L, 3) ? static_cast<int>(lua_tonumber(L, 3)) : 1;

    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::BuildFactory;
    cmd.blueprint_id = bp_id;

    for (int i = 0; i < count; i++) {
        route_units_command(L, 1, cmd);
    }
    return 0;
}

static int l_IssueMoveOffFactory(lua_State* L) {
    auto target_pos = extract_position(L, 2, "IssueMoveOffFactory");
    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::Move;
    cmd.from_factory = true;
    cmd.target_pos = target_pos;
    return issue_and_return(L, cmd, "RULEUCC_Move");
}

// IssueFactoryRallyPoint(units, position): one Move more in the list of what the factories tell
// their products (0x006f8ecb).
static int l_IssueFactoryRallyPoint(lua_State* L) {
    auto* sim = get_sim(L);
    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::Move;
    cmd.for_products = true;
    cmd.target_pos = extract_position(L, 2, "IssueFactoryRallyPoint");
    const auto ids = factory_ids(L, 1, "RULEUCC_Move");
    if (sim && !ids.empty()) sim->route_command(ids, cmd, /*clear_existing=*/false);
    return 0;
}

// IssueClearFactoryCommands(units): empties the list of what the factories tell their products,
// and not what they are to build (exe 0x006f9000).
static int l_IssueClearFactoryCommands(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) return 0;
    for (u32 id : collect_unit_ids(L, 1))
        static_cast<sim::Unit*>(sim->entity_registry().find(id))->clear_factory_orders();
    return 0;
}

static int l_IssueReclaim(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) return 0;

    auto* target = check_entity(L, 2);
    if (!target) return 0;

    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::Reclaim;
    cmd.target_id = target->entity_id();
    cmd.target_pos = target->position();
    route_units_command(L, 1, cmd, "RULEUCC_Reclaim");
    return 0;
}

// Is there such a script? Asked of the disk once for each, since a map has thousands of props
// of a few kinds.
static bool script_exists(lua_State* L, const std::string& path) {
    lua_pushstring(L, "__osc_script_exists");
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushstring(L, "__osc_script_exists");
        lua_pushvalue(L, -2);
        lua_rawset(L, LUA_REGISTRYINDEX);
    }
    lua_pushstring(L, path.c_str());
    lua_rawget(L, -2);
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        const auto* vfs = osc::lua::LuaState::get_vfs(L);
        lua_pushstring(L, path.c_str());
        lua_pushboolean(L, vfs && vfs->file_exists(path));
        lua_rawset(L, -3);
        lua_pushstring(L, path.c_str());
        lua_rawget(L, -2);
    }
    const bool exists = lua_toboolean(L, -1) != 0;
    lua_pop(L, 2);
    return exists;
}

// The script class of a prop, or nothing if it has none of its own (exe 0x0067ddf0): from the
// blueprint's ScriptModule or the _script.lua beside it, by ScriptClass or TypeClass. Pushes
// the class and returns true, or nothing and false. `bp_idx` is absolute.
static bool push_prop_script_class(lua_State* L, int bp_idx, const std::string& source) {
    const auto field = [&](const char* name) {
        lua_pushstring(L, name);
        lua_gettable(L, bp_idx);
        std::string text = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
        lua_pop(L, 1);
        return text;
    };
    std::string module_path = field("ScriptModule");
    std::string class_name = field("ScriptClass");
    if (class_name.empty()) class_name = "TypeClass";
    if (module_path.empty()) {
        module_path = source.substr(0, source.rfind('_')) + "_script.lua";
        if (!script_exists(L, module_path)) return false;
    }

    // import() remembers what it has loaded.
    lua_pushstring(L, "import");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (!lua_isfunction(L, -1)) { lua_pop(L, 1); return false; }
    lua_pushstring(L, module_path.c_str());
    if (lua_pcall(L, 1, 1, 0) != 0) {
        spdlog::warn("prop script class: import('{}') failed: {}",
                     module_path, lua_tostring(L, -1));
        lua_pop(L, 1);
        return false;
    }
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return false; }

    // In the module's own table.
    lua_pushstring(L, class_name.c_str());
    lua_gettable(L, -2);
    lua_remove(L, -2); // drop the module table
    if (!lua_istable(L, -1)) {
        spdlog::warn("prop script class: '{}' not found in '{}'",
                     class_name, module_path);
        lua_pop(L, 1);
        return false;
    }
    return true;
}

/// From the blueprint's sizes (sim/blueprint_shape.hpp), never from the mesh.
static void apply_blueprint_collision(lua_State* L, sim::Entity& e,
                                      blueprints::BlueprintStore* store,
                                      const std::string& bp_id) {
    if (!store) return;
    auto* entry = store->find(bp_id);
    if (!entry) return;
    store->push_lua_table(*entry, L);
    if (lua_istable(L, -1))
        e.set_collision_shape(sim::blueprint_shape(L, lua_gettop(L), sim::CollisionShapeType::BOX));
    lua_pop(L, 1);
}

void revert_unit_collision_shape(lua_State* L, sim::SimState& sim, sim::Unit& unit) {
    // Without a shape in the blueprint there is none (FAF 0x0067ae70).
    unit.set_collision_shape({});
    apply_blueprint_collision(L, unit, sim.blueprint_store(), unit.blueprint_id());
}

// For CreateProp, CreatePropHPR and the props of a map.
u32 create_prop(lua_State* L, sim::SimState& sim, const char* blueprint_path,
                f32 x, f32 y, f32 z, const sim::Quaternion& orientation,
                f32 scale_x, f32 scale_y, f32 scale_z) {
    auto prop = std::make_unique<sim::Prop>();
    prop->set_blueprint_id(blueprint_path);
    prop->set_position({x, y, z});
    prop->set_orientation(orientation);
    prop->set_scale(scale_x, scale_y, scale_z);
    prop->set_fraction_complete(1.0f);
    apply_blueprint_collision(L, *prop, sim.blueprint_store(), blueprint_path);

    u32 id = sim.entity_registry().register_entity(std::move(prop));
    auto* prop_ptr = sim.entity_registry().find(id);
    if (!prop_ptr) { lua_pushnil(L); return 0; }

    // For the log: every prop is made here.
    {
        auto& led = sim::prop_ledger();
        led.created++;
        led.created_by_blueprint[blueprint_path]++;

        // For the log: how high over the ground it was made. A wreck on the sea bed is right.
        if (auto* terr = sim.terrain()) {
            const f32 d = y - terr->get_terrain_height(x, z);
            if (d > 1.0f) {
                led.born_airborne++;
                if (d > led.born_worst_delta) led.born_worst_delta = d;
                // Which script made it.
                std::string site = "<no lua frame — C++ created it>";
                lua_Debug ar;
                if (lua_getstack(L, 1, &ar) && lua_getinfo(L, "Sl", &ar) &&
                    ar.currentline > 0) {
                    site = std::string(ar.short_src) + ":" +
                           std::to_string(ar.currentline);
                    // Whose wreck it is, from the first local variable of the script, for the
                    // blueprint is the same for all.
                    if (const char* ln = lua_getlocal(L, &ar, 1)) {
                        (void)ln;
                        if (lua_istable(L, -1)) {
                            lua_pushstring(L, "BlueprintId");
                            lua_gettable(L, -2);
                            if (lua_type(L, -1) == LUA_TSTRING)
                                site += " [" +
                                        std::string(lua_tostring(L, -1)) + "]";
                            lua_pop(L, 1);
                        }
                        lua_pop(L, 1);
                    }
                }
                auto& s = led.born_airborne_by_site[site];
                s.count++;
                s.blueprints[blueprint_path]++;
                if (s.samples.size() < 8) s.samples.push_back({x, y, z, d});
            }
        }
    }

    // First, because the class and the values come from it.
    auto* store = sim.blueprint_store();
    auto* entry = store ? store->find(blueprint_path) : nullptr;
    if (store && !entry)
        spdlog::debug("create_prop: no blueprint for '{}'", blueprint_path);
    claim_ground_of_prop(L, sim, *prop_ptr);

    lua_newtable(L);
    int tbl = lua_gettop(L);

    if (entry) {
        store->push_lua_table(*entry, L);
        lua_pushstring(L, "Blueprint");
        lua_pushvalue(L, -2);
        lua_rawset(L, tbl); // prop_table.Blueprint = bp_table

        // A prop has categories too. From the list, since only units have a CategoriesHash.
        const int bp_tbl = lua_gettop(L);
        lua_pushstring(L, "CategoriesHash");
        lua_rawget(L, bp_tbl);
        if (lua_istable(L, -1)) {
            const int hash_tbl = lua_gettop(L);
            lua_pushnil(L);
            while (lua_next(L, hash_tbl) != 0) {
                if (lua_isstring(L, -2) && lua_toboolean(L, -1))
                    prop_ptr->add_category(lua_tostring(L, -2));
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);
        lua_pushstring(L, "Categories");
        lua_rawget(L, bp_tbl);
        if (lua_istable(L, -1)) {
            const int cat_tbl = lua_gettop(L);
            const int n = luaL_getn(L, cat_tbl);
            for (int i = 1; i <= n; i++) {
                lua_rawgeti(L, cat_tbl, i);
                if (lua_type(L, -1) == LUA_TSTRING)
                    prop_ptr->add_category(lua_tostring(L, -1));
                lua_pop(L, 1);
            }

            // FAF asks for bp.Categories.INVULNERABLE by name, so the list gets a metatable
            // that answers to names. Not further keys: a loop over the list would find them.
            // Once for each blueprint.
            if (n > 0) {
                if (lua_getmetatable(L, cat_tbl)) {
                    lua_pop(L, 1);          // already installed by an earlier prop
                } else {
                    lua_newtable(L);        // meta
                    lua_pushstring(L, "__index");
                    lua_newtable(L);        // hash: NAME -> true
                    for (int i = 1; i <= n; i++) {
                        lua_rawgeti(L, cat_tbl, i);
                        if (lua_type(L, -1) == LUA_TSTRING) {
                            lua_pushvalue(L, -1);   // key
                            lua_pushboolean(L, 1);  // value
                            lua_rawset(L, -4);      // hash[name] = true
                        }
                        lua_pop(L, 1);
                    }
                    lua_rawset(L, -3);      // meta.__index = hash
                    lua_setmetatable(L, cat_tbl);
                }
            }
        }
        lua_pop(L, 1);
    }

    // Its own class, else the base class, else only the engine's methods.
    bool have_class = entry && push_prop_script_class(L, lua_gettop(L), entry->source);
    if (!have_class) {
        lua_pushstring(L, "__prop_class");
        lua_rawget(L, LUA_GLOBALSINDEX);
    }
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_pushstring(L, "moho");
        lua_rawget(L, LUA_GLOBALSINDEX);
        if (lua_istable(L, -1)) {
            lua_pushstring(L, "prop_methods");
            lua_rawget(L, -2);
            lua_remove(L, -2);
        }
    }
    if (lua_istable(L, -1)) {
        // The table has to be below the class.
        lua_pushvalue(L, tbl);
        lua_insert(L, -2);
        lua_setmetatable(L, -2); // pops the class
        lua_pop(L, 1);           // pop the tbl copy
    } else {
        lua_pop(L, 1);
    }
    if (entry) lua_pop(L, 1); // the blueprint table

    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, prop_ptr);
    lua_rawset(L, tbl);

    osc::lua::set_handle_entity_id(L, tbl, id);

    lua_pushvalue(L, tbl);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    prop_ptr->set_lua_table_ref(ref);

    lua_pushstring(L, "OnCreate");
    lua_gettable(L, tbl);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, tbl); // self
        if (lua_pcall(L, 1, 0, 0) != 0) {
            spdlog::warn("Prop OnCreate error: {}", lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    } else {
        spdlog::debug("create_prop: no OnCreate for '{}'", blueprint_path);
        lua_pop(L, 1);
    }

    return id;
}

static int l_SplitProp(lua_State* L) {
    auto* sim = get_sim(L);
    auto* source = check_entity(L, 1);
    const char* child_blueprint = luaL_checkstring(L, 2);
    if (!sim || !source || !source->is_prop()) {
        lua_newtable(L);
        return 1;
    }

    const u32 source_id = source->entity_id();
    auto* bones = source->bone_data();
    if (!bones) {
        if (auto* cache = sim->bone_cache()) {
            source->set_bone_data(cache->get(source->blueprint_id(), L));
            bones = source->bone_data();
        }
    }
    const i32 count = bones ? bones->bone_count() : 0;
    lua_newtable(L);
    const int result = lua_gettop(L);
    for (i32 bone = 0; bone < count; ++bone) {
        const auto position = sim::entity_bone_world_position(*source, bone);
        const auto orientation =
            sim::entity_bone_world_orientation(*source, bone);
        create_prop(L, *sim, child_blueprint, position.x, position.y,
                    position.z, orientation);
        lua_rawseti(L, result, bone + 1);
    }

    // By the script's Destroy if it has one, so that everything is given back.
    lua_pushstring(L, "Destroy");
    lua_gettable(L, 1);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, 1);
        if (lua_pcall(L, 1, 0, 0) != 0) {
            spdlog::warn("SplitProp Destroy error: {}", lua_tostring(L, -1));
            lua_pop(L, 1);
            sim->entity_registry().unregister_entity(source_id);
        }
    } else {
        lua_pop(L, 1);
        sim->entity_registry().unregister_entity(source_id);
    }
    return 1;
}

static int l_CreateProp(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) { lua_pushnil(L); return 1; }

    f32 x = 0, y = 0, z = 0;
    if (lua_istable(L, 1)) {
        lua_rawgeti(L, 1, 1);
        if (lua_isnumber(L, -1)) x = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        lua_rawgeti(L, 1, 2);
        if (lua_isnumber(L, -1)) y = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        lua_rawgeti(L, 1, 3);
        if (lua_isnumber(L, -1)) z = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
    }

    const char* bp_path = lua_isstring(L, 2) ? lua_tostring(L, 2) : "";

    create_prop(L, *sim, bp_path, x, y, z, sim::Quaternion{});
    return 1; // prop Lua table (or nil) on stack
}

// _c_CreateShield(self, spec), called by the script's shield class. spec has Owner, the unit.
static int l_CreateShield(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) return 0;

    if (!lua_istable(L, 1) || !lua_istable(L, 2)) {
        spdlog::warn("_c_CreateShield: expected (self_table, spec_table)");
        return 0;
    }

    lua_pushstring(L, "Owner");
    lua_rawget(L, 2);
    if (!lua_istable(L, -1)) {
        spdlog::warn("_c_CreateShield: spec.Owner is not a table");
        lua_pop(L, 1);
        return 0;
    }
    int owner_tbl = lua_gettop(L);

    auto* owner_entity = check_entity(L, owner_tbl);
    if (!owner_entity || !owner_entity->is_unit()) {
        spdlog::warn("_c_CreateShield: spec.Owner has no valid _c_object unit");
        lua_pop(L, 1); // pop owner table
        return 0;
    }

    auto* owner = static_cast<sim::Unit*>(owner_entity);

    lua_pushstring(L, "Size");
    lua_rawget(L, 2);
    f32 size = lua_isnumber(L, -1) ? static_cast<f32>(lua_tonumber(L, -1)) : 10.0f;
    lua_pop(L, 1);

    lua_pushstring(L, "ShieldMaxHealth");
    lua_rawget(L, 2);
    f32 max_hp = lua_isnumber(L, -1) ? static_cast<f32>(lua_tonumber(L, -1)) : 250.0f;
    lua_pop(L, 1);

    // "Bubble" unless the script says otherwise.
    std::string shield_type = "Bubble"; // default
    lua_pushstring(L, "PersonalShield");
    lua_rawget(L, 2);
    if (lua_toboolean(L, -1)) shield_type = "Personal";
    lua_pop(L, 1);
    if (shield_type != "Personal") {
        lua_pushstring(L, "PersonalBubble");
        lua_rawget(L, 2);
        if (lua_toboolean(L, -1)) shield_type = "Personal";
        lua_pop(L, 1);
    }

    lua_pop(L, 1); // pop owner table

    auto shield = std::make_unique<sim::Shield>();
    shield->set_army(owner->army());
    shield->set_position(owner->position());
    shield->set_blueprint_id("shield");
    shield->owner_id = owner->entity_id();
    shield->size = size;
    shield->shield_type = shield_type;
    shield->set_max_health(max_hp);
    shield->set_health(max_hp);
    shield->set_fraction_complete(1.0f);

    u32 id = sim->entity_registry().register_entity(std::move(shield));
    auto* shield_ptr = static_cast<sim::Shield*>(sim->entity_registry().find(id));
    if (!shield_ptr) {
        spdlog::warn("_c_CreateShield: failed to register shield entity");
        lua_pop(L, 1); // pop owner table
        return 0;
    }

    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, shield_ptr);
    lua_rawset(L, 1);

    osc::lua::set_handle_entity_id(L, 1, id);

    lua_pushvalue(L, 1);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    shield_ptr->set_lua_table_ref(ref);

    owner->set_shield_entity_id(id);

    spdlog::debug("_c_CreateShield: entity #{} for owner #{} (army {}), size={:.1f}, maxHP={:.0f}",
                 id, owner->entity_id(), owner->army(), size, max_hp);

    // OnCreate is called by the class itself; twice would be a fault.

    return 0; // _c_CreateShield returns nothing (self is already on caller's stack)
}

// CreatePropHPR(blueprint, x, y, z, heading, pitch, roll)
static int l_CreatePropHPR(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) { lua_pushnil(L); return 1; }

    const char* bp_path = lua_isstring(L, 1) ? lua_tostring(L, 1) : "";
    f32 x = lua_isnumber(L, 2) ? static_cast<f32>(lua_tonumber(L, 2)) : 0;
    f32 y = lua_isnumber(L, 3) ? static_cast<f32>(lua_tonumber(L, 3)) : 0;
    f32 z = lua_isnumber(L, 4) ? static_cast<f32>(lua_tonumber(L, 4)) : 0;
    f32 heading = lua_isnumber(L, 5) ? static_cast<f32>(lua_tonumber(L, 5)) : 0;
    f32 pitch   = lua_isnumber(L, 6) ? static_cast<f32>(lua_tonumber(L, 6)) : 0;
    f32 roll    = lua_isnumber(L, 7) ? static_cast<f32>(lua_tonumber(L, 7)) : 0;

    create_prop(L, *sim, bp_path, x, y, z,
                sim::euler_to_quat(heading, pitch, roll));
    return 1;
}

// GetReclaimablesInRect(rect) -> props
static int l_GetReclaimablesInRect(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) {
        lua_newtable(L);
        return 1;
    }

    // As in GetUnitsInRect.
    f32 x0, z0, x1, z1;
    read_rect_arg(L, 1, "GetReclaimablesInRect", x0, z0, x1, z1);

    auto ids = sim->entity_registry().collect_in_rect(x0, z0, x1, z1, /*with_going=*/true);

    lua_newtable(L);
    int result = lua_gettop(L);
    int idx = 1;

    for (u32 eid : ids) {
        auto* e = sim->entity_registry().find(eid);
        if (!e || !e->is_prop()) continue; // so is a rock (0x00762810)
        if (e->lua_table_ref() < 0) continue;

        lua_pushnumber(L, idx++);
        lua_rawgeti(L, LUA_REGISTRYINDEX, e->lua_table_ref());
        lua_rawset(L, result);
    }

    return 1;
}

static int l_IssuePatrol(lua_State* L) {
    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::Patrol;
    if (!read_order_place(L, 2, "IssuePatrol", cmd)) return 0;
    route_units_command(L, 1, cmd, "RULEUCC_Patrol");
    return 0;
}

// == IssueForm*(units, target or position, formation, degrees) ==
// One order for all of them, so that they know that they belong together.
static int issue_formation(lua_State* L, sim::CommandType type, const char* source) {
    auto* state = get_sim(L);
    sim::UnitCommand cmd;
    cmd.type = type;
    cmd.formation_name = luaL_checkstring(L, 3);
    cmd.in_formation = type != sim::CommandType::Attack;
    cmd.formation_heading = static_cast<f32>(luaL_checknumber(L, 4));
    if (!std::isfinite(cmd.formation_heading)) return luaL_error(L, "formation heading must be finite");
    auto* target = type == sim::CommandType::Attack ? check_entity(L, 2) : nullptr;
    if (target) {cmd.target_id=target->entity_id(); cmd.target_pos=target->position();}
    else if (!read_order_place(L, 2, source, cmd)) return 0;
    cmd.command_id = state ? state->next_command_id() : 0;
    route_units_command(L, 1, cmd, type == sim::CommandType::Attack ? "RULEUCC_Attack"
                                   : type == sim::CommandType::Patrol ? "RULEUCC_Patrol"
                                                                      : "RULEUCC_Move");
    // These two return nothing (0x006fa9b4, 0x006fbb27).
    if (type == sim::CommandType::Attack || type == sim::CommandType::Patrol) return 0;
    lua_pushnumber(L, static_cast<lua_Number>(cmd.command_id));
    return 1;
}
static int l_IssueFormMove(lua_State* L) { return issue_formation(L,sim::CommandType::Move,"IssueFormMove"); }
static int l_IssueFormAggressiveMove(lua_State* L) { return issue_formation(L,sim::CommandType::AggressiveMove,"IssueFormAggressiveMove"); }
static int l_IssueFormAttack(lua_State* L) { return issue_formation(L,sim::CommandType::Attack,"IssueFormAttack"); }
static int l_IssueFormPatrol(lua_State* L) { return issue_formation(L,sim::CommandType::Patrol,"IssueFormPatrol"); }

// IssueTransportLoad(units, transport)
static int l_IssueTransportLoad(lua_State* L) {
    // The transport is one unit and no list.
    auto* target = check_entity(L, 2);
    if (!target || !target->is_unit()) return 0;

    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::TransportLoad;
    cmd.target_id = target->entity_id();
    cmd.target_pos = target->position();

    route_units_command(L, 1, cmd);

    return 0;
}

// IssueTransportUnload(transports, position)
static int l_IssueTransportUnload(lua_State* L) {
    auto target_pos = extract_position(L, 2, "IssueTransportUnload");

    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::TransportUnload;
    cmd.target_pos = target_pos;

    route_units_command(L, 1, cmd, "RULEUCC_Transport");

    return 0;
}

// IssueTransportUnloadSpecific(transports, category, position): what they carry of that
// category gets off there (Moho 0x102d2460). The cargo has the order as well.
static int l_IssueTransportUnloadSpecific(lua_State* L) {
    auto* sim = get_sim(L);
    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::TransportUnloadSpecific;
    cmd.target_pos = extract_position(L, 3, "IssueTransportUnloadSpecific");
    std::vector<u32> ids;
    for (u32 id : collect_unit_ids(L, 1)) {
        const auto* e = sim ? sim->entity_registry().find(id) : nullptr;
        if (!e || !e->is_unit()) continue;
        ids.push_back(id);
        for (u32 cargo_id : static_cast<const sim::Unit*>(e)->cargo_ids()) {
            const auto* cargo = sim->entity_registry().find(cargo_id);
            if (cargo && cargo->is_unit() && lua::unit_matches_category(L, 2, static_cast<const sim::Unit*>(cargo)->categories()))
                ids.push_back(cargo_id);
        }
    }
    if (sim && !ids.empty()) sim->route_command(ids, cmd, false);
    return 0;
}

static int l_IssueNuke(lua_State* L) {
    auto target_pos = extract_position(L, 2, "IssueNuke");
    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::Nuke;
    cmd.target_pos = target_pos;
    route_units_command(L, 1, cmd, "RULEUCC_Nuke");
    return 0;
}

// IssueTactical(units, entity or position)
static int l_IssueTactical(lua_State* L) {
    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::Tactical;

    auto* target = check_entity(L, 2);
    if (target) {
        cmd.target_id = target->entity_id();
        cmd.target_pos = target->position();
    } else {
        cmd.target_pos = extract_position(L, 2, "IssueTactical");
    }
    route_units_command(L, 1, cmd, "RULEUCC_Tactical");
    return 0;
}

// IssueSiloBuildNuke(units) and IssueSiloBuildTactical(units): one missile more for each to
// build (Moho 0x102ceaa0). Not an order in the units' lists.
static int l_IssueSiloBuildNuke(lua_State* L) {
    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::BuildSiloNuke;
    route_units_command(L, 1, cmd);
    return 0;
}

static int l_IssueSiloBuildTactical(lua_State* L) {
    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::BuildSiloTactical;
    route_units_command(L, 1, cmd);
    return 0;
}

static int l_IssueOverCharge(lua_State* L) {
    auto* target = check_entity(L, 2);
    if (!target) return 0;

    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::Overcharge;
    cmd.target_id = target->entity_id();
    cmd.target_pos = target->position();
    route_units_command(L, 1, cmd, "RULEUCC_Overcharge");
    return 0;
}

static int l_IssueSacrifice(lua_State* L) {
    auto* target = check_entity(L, 2);
    if (!target || !target->is_unit()) return 0;

    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::Sacrifice;
    cmd.target_id = target->entity_id();
    cmd.target_pos = target->position();
    route_units_command(L, 1, cmd, "RULEUCC_Sacrifice");
    return 0;
}

// IssueScript(units, {TaskName, ...}) (exe 0x006fd220): a task of the scripts, behind the other
// orders. The AI upgrades its commander with it. EnhanceTask is a command of our own, any other
// name is a file (lua/script_task.hpp).
static int l_IssueScript(lua_State* L) {
    std::string task, enhancement;
    if (lua_istable(L, 2)) {
        lua_pushstring(L, "TaskName");
        lua_gettable(L, 2);
        if (lua_isstring(L, -1)) task = lua_tostring(L, -1);
        lua_pop(L, 1);

        lua_pushstring(L, "Enhancement");
        lua_gettable(L, 2);
        if (lua_isstring(L, -1)) enhancement = lua_tostring(L, -1);
        lua_pop(L, 1);
    }

    auto* sim = get_sim(L);
    sim::UnitCommand cmd;
    if (task == "EnhanceTask" && !enhancement.empty()) {
        cmd.type = sim::CommandType::Enhance;
        // Its name is in blueprint_id, as for other commands with a name.
        cmd.blueprint_id = enhancement;
    } else {
        cmd.type = sim::CommandType::Script;
        cmd.script_params = osc::lua::script_params_text(L, 2);
    }
    cmd.command_id = sim ? sim->next_command_id() : 0;
    route_units_command(L, 1, cmd);
    return 0;
}

static int l_IssueTeleport(lua_State* L) {
    auto target_pos = extract_position(L, 2, "IssueTeleport");
    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::Teleport;
    cmd.target_pos = target_pos;
    route_units_command(L, 1, cmd, "RULEUCC_Teleport");
    return 0;
}

// IssueTeleportToBeacon(units, entity or place) (exe 0x006fe2d0): the order to unload, at a unit.
// Only a transport of the category TELEPORTATION would keep the unit as the end of its gate
// (0x00610cd7), and neither game has one.
static int l_IssueTeleportToBeacon(lua_State* L) {
    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::TransportUnload;
    if (read_order_target(L, 2, "IssueTeleportToBeacon", cmd)) route_units_command(L, 1, cmd, "RULEUCC_Transport");
    return 0;
}

/// An order that is only its name. Like any other it waits until those before it are done.
template <sim::CommandType Type>
static int l_IssuePlain(lua_State* L) {
    sim::UnitCommand cmd;
    cmd.type = Type;
    route_units_command(L, 1, cmd);
    return 0;
}

// IssueFerry(units, position): one point more of the route.
static int l_IssueFerry(lua_State* L) {
    auto target_pos = extract_position(L, 2, "IssueFerry");
    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::Ferry;
    cmd.target_pos = target_pos;
    route_units_command(L, 1, cmd, "RULEUCC_Ferry");
    return 0;
}

// ====================================================================
// Registration
// ====================================================================

static void refresh_army_ui(sim::SimState& sim, i32 army) {
    for (u32 id : sim.entity_registry().ordered_unit_ids(army))
        if (auto* e = sim.entity_registry().find(id)) e->request_ui_refresh();
}

void register_sim_bindings(LuaState& state, sim::SimState& sim) {
    lua_State* L = state.raw();

    state.register_function("_c_CreateEntity", l_c_CreateEntity);
    state.register_function("CreateUnit", l_CreateUnit);
    state.register_function("CreateUnitHPR", l_CreateUnitHPR);
    state.register_function("CreateUnit2", l_CreateUnit2);
    state.register_function("CreateInitialArmyUnit", l_CreateInitialArmyUnit);

    lua_pushstring(L, "__osc_create_building_unit");
    lua_pushcfunction(L, l_create_building_unit);
    lua_rawset(L, LUA_REGISTRYINDEX);

    // So that a thread's Destroy() finds it.
    sim.thread_manager().register_in_registry(L);
    state.register_function("ForkThread", l_ForkThread);
    state.register_function("KillThread", l_KillThread);

    state.register_function("GetGameTimeSeconds", l_GetGameTimeSeconds);
    state.register_function("GetGameTick", l_GetGameTick);
    state.register_function("SecondsPerTick", l_SecondsPerTick);
    state.register_function("ListArmies", l_ListArmies);
    state.register_function("GetFocusArmy", l_GetFocusArmy);
    state.register_function("SetFocusArmy", l_SetFocusArmy);
    state.register_function("GetArmyBrain", l_GetArmyBrain);
    // IsGameOver(): the scripts have called EndGame(). Not whether anybody has lost: they wait
    // in loops for this.
    state.register_function("IsGameOver", [](lua_State* L) -> int {
        auto* sim = get_sim(L);
        lua_pushboolean(L, sim && sim->game_ended());
        return 1;
    });

    state.register_function("GetEntityById", l_GetEntityById);
    state.register_function("Warp", l_Warp);
    // TryCopyPose(unitFrom, entityTo, copyTransform) -> was it copied? The wreck lies as its
    // unit died, with the bones that were hidden still hidden. Only between two of the same
    // skeleton (exe 0x00764670). With the last argument the place and the way it lay go with
    // it, for the picture alone.
    state.register_function("TryCopyPose", [](lua_State* L) -> int {
        const auto* unit = check_unit(L, 1);
        auto* to = check_entity(L, 2);
        const auto* from = unit ? unit->bone_data() : nullptr;
        // The skeleton of the mesh that the script gave the wreck.
        auto* cache = get_sim(L) ? get_sim(L)->bone_cache() : nullptr;
        const auto* into = from && cache && to && to->is_prop()
            ? cache->get(to->blueprint_id(), L, to->mesh_override()) : nullptr;
        const bool same = into && from->same_skeleton(*into);
        if (same) {
            auto pose = std::make_unique<sim::CopiedPose>();
            pose->palette = unit->animated_bone_matrices();
            for (size_t i = 0; i < pose->palette.size(); ++i)
                if (unit->is_bone_hidden(static_cast<i32>(i)))
                    pose->palette[i] = sim::kHiddenBone;
            if (lua_toboolean(L, 3)) pose->unit_place = {unit->position(), unit->orientation()};
            pose->prop_place = {to->position(), to->orientation()};
            const auto &lo = from->mesh_min, &hi = from->mesh_max;
            pose->reach = from->model_scale *
                maths::length(std::max(-lo.x, hi.x), std::max(-lo.y, hi.y), std::max(-lo.z, hi.z));
            static_cast<sim::Prop&>(*to).set_copied_pose(std::move(pose));
        }
        lua_pushboolean(L, same);
        return 1;
    });
    state.register_function("IsDestroyed", l_IsDestroyed);
    state.register_function("IsUnit", l_IsUnit);
    state.register_function("IsEntity", l_IsEntity);
    state.register_function("IsProjectile", l_IsProjectile);
    state.register_function("IsCollisionBeam", l_IsCollisionBeam);
    state.register_function("ArmyGetHandicap", l_ArmyGetHandicap);
    state.register_function("_c_CreateShield", l_CreateShield);

    state.register_function("GetTerrainHeight", l_GetTerrainHeight);
    state.register_function("GetSurfaceHeight", l_GetSurfaceHeight);
    state.register_function("GetTerrainType", l_GetTerrainType);
    // GetTerrainTypeOffset(x, z) -> a number, the HeightOffset of the type of ground there, or
    // 0 (exe 0x00760420). Scripts add it to the height of a wreck.
    state.register_function("GetTerrainTypeOffset", [](lua_State* L) -> int {
        f32 x = static_cast<f32>(luaL_checknumber(L, 1));
        f32 z = static_cast<f32>(luaL_checknumber(L, 2));
        push_terrain_type(L, terrain_type_code(L, x, z));
        f64 offset = 0.0;
        if (lua_istable(L, -1)) {
            lua_pushstring(L, "HeightOffset");
            lua_rawget(L, -2);
            if (lua_isnumber(L, -1)) offset = lua_tonumber(L, -1);
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
        lua_pushnumber(L, offset);
        return 1;
    });
    state.register_function("SetPlayableRect", [](lua_State* L) -> int {
        auto* sim = get_sim(L);
        if (!sim) return 0;
        f32 x0 = static_cast<f32>(lua_tonumber(L, 1));
        f32 z0 = static_cast<f32>(lua_tonumber(L, 2));
        f32 x1 = static_cast<f32>(lua_tonumber(L, 3));
        f32 z1 = static_cast<f32>(lua_tonumber(L, 4));
        if (!sim->set_playable_rect(x0, z0, x1, z1))
            spdlog::warn("SetPlayableRect refused ({}, {}) to ({}, {}): no part of it is on the map",
                         x0, z0, x1, z1);
        return 0;
    });
    // SetNavigatorPersonalPosMaxDistance(distance), which FAF's patch adds: how far off an
    // entry of its path may be that a unit makes for in a straight line (Route::skip_ahead).
    state.register_function("SetNavigatorPersonalPosMaxDistance",
                            [](lua_State* L) -> int {
        auto* sim = get_sim(L);
        if (!sim) return 0;
        f32 d = static_cast<f32>(luaL_checknumber(L, 1));
        sim->set_navigator_personal_pos_max_distance(d);
        return 0;
    });
    // FlattenMapRect(x, z, sizex, sizez, height), for good (exe 0x007607a0). The scripts level
    // the ground under a building with it.
    state.register_function("FlattenMapRect", [](lua_State* L) -> int {
        auto* sim = get_sim(L);
        if (!sim) return 0;
        f32 x = static_cast<f32>(luaL_checknumber(L, 1));
        f32 z = static_cast<f32>(luaL_checknumber(L, 2));
        f32 sizex = static_cast<f32>(luaL_checknumber(L, 3));
        f32 sizez = static_cast<f32>(luaL_checknumber(L, 4));
        f32 elevation = static_cast<f32>(luaL_checknumber(L, 5));
        sim->flatten_map_rect(x, z, sizex, sizez, elevation);
        return 0;
    });

    setup_categories_global(L);
    state.register_function("ParseEntityCategory", parse_entity_category);
    state.register_function("EntityCategoryContains",
                            l_EntityCategoryContains);
    state.register_function("EntityCategoryFilterDown",
                            l_EntityCategoryFilterDown);
    state.register_function("EntityCategoryFilterOut",
                            l_EntityCategoryFilterOut);
    state.register_function("EntityCategoryGetUnitList",
                            l_EntityCategoryGetUnitList);
    state.register_function("EntityCategoryCount", l_EntityCategoryCount);

    state.register_function("EulerToQuaternion", l_EulerToQuaternion);
    state.register_function("OrientFromDir", l_OrientFromDir);
    state.register_function("Vector", l_Vector);
    state.register_function("Vector2", l_Vector2);
    state.register_function("IsProp", l_IsProp);
    state.register_function("VDist3", l_VDist3);
    state.register_function("VDist3Sq", l_VDist3Sq);
    state.register_function("VDist2", l_VDist2);
    state.register_function("VDist2Sq", l_VDist2Sq);
    state.register_function("VAdd", l_VAdd);
    state.register_function("VDiff", l_VDiff);
    state.register_function("VMult", l_VMult);
    state.register_function("VDot", l_VDot);
    state.register_function("VPerpDot", l_VPerpDot);
    state.register_function("MATH_IRound", l_MATH_IRound);
    state.register_function("MATH_Lerp", l_MATH_Lerp);
    state.register_function("Random", l_Random);

    state.register_function("STR_GetTokens", l_STR_GetTokens);
    state.register_function("STR_Utf8Len", l_STR_Utf8Len);
    state.register_function("STR_Utf8SubString", l_STR_Utf8SubString);
    state.register_function("STR_itox", l_STR_itox);
    state.register_function("STR_xtoi", l_STR_xtoi);

    state.register_function("Trace", l_Trace);

    // Shapes for tests, which last one tick.
    state.register_function("DrawCircle", l_DrawCircle);
    state.register_function("DrawLinePop", l_DrawLinePop);
    state.register_function("DrawLine", l_DrawLine);
    state.register_function("DebugGetSelection", l_DebugGetSelection);

    state.register_function("CreateEmitterAtBone", l_CreateEmitterAtBone);
    state.register_function("CreateEmitterAtEntity", l_CreateEmitterAtEntity);
    state.register_function("CreateEmitterOnEntity", l_CreateEmitterOnEntity);
    state.register_function("CreateAttachedEmitter", l_CreateAttachedEmitter);
    state.register_function("CreateAttachedBeam", l_CreateAttachedBeam);
    state.register_function("AttachBeamToEntity", l_AttachBeamToEntity);
    state.register_function("AttachBeamEntityToEntity", l_AttachBeamEntityToEntity);
    state.register_function("CreateBeamEntityToEntity", l_AttachBeamEntityToEntity); // same
    state.register_function("CreateBeamEmitter", l_CreateBeamEmitter);
    state.register_function("CreateTrail", l_CreateTrail);
    state.register_function("OkayToMessWithArmy", l_OkayToMessWithArmy);
    state.register_function("CreateBeamEmitterOnEntity", l_CreateAttachedEmitter); // same sig as attached
    state.register_function("CreateLightParticle", l_CreateLightParticle);
    state.register_function("CreateLightParticleIntel", l_CreateLightParticle); // same
    state.register_function("CreateDecal", l_CreateDecal);
    state.register_function("CreateSplat", l_CreateSplat);
    state.register_function("CreateSplatOnBone", l_CreateSplatOnBone);
    // Handles that return themselves, so that calls can be chained.
    state.register_function("CreateAnimator", l_CreateAnimator);
    state.register_function("CreateAimController", l_CreateAimController);
    state.register_function("CreateBuilderArmController", l_CreateBuilderArmController);
    state.register_function("CreateCollisionDetector", l_CreateCollisionDetector);
    state.register_function("CreateFootPlantController", l_CreateFootPlantController);
    state.register_function("CreateRotator", l_CreateRotator);
    state.register_function("CreateSlider", l_CreateSlider);
    state.register_function("CreateSlaver", l_CreateSlaver);
    state.register_function("CreateStorageManip", l_CreateStorageManip);
    state.register_function("CreateThrustController", l_CreateThrustController);

    // The thread sleeps until it is done.
    state.register_function("WaitFor", l_WaitFor);
    state.register_function("CreateProp", l_CreateProp);
    state.register_function("CreatePropHPR", l_CreatePropHPR);
    state.register_function("SplitProp", l_SplitProp);

    state.register_function("CreateEconomyEvent", l_CreateEconomyEvent);
    state.register_function("EconomyEventIsDone", l_EconomyEventIsDone);
    state.register_function("RemoveEconomyEvent", l_RemoveEconomyEvent);

    state.register_function("SetAlliance", l_SetAlliance);
    state.register_function("SetAllianceOneWay", l_SetAllianceOneWay);
    state.register_function("IsAlly", l_IsAlly);
    state.register_function("IsEnemy", l_IsEnemy);
    state.register_function("IsNeutral", l_IsNeutral);
    state.register_function("SetCommandSource", l_SetCommandSource);
    state.register_function("ArmyInitializePrebuiltUnits", [](lua_State* L) -> int {
        // There are none in a skirmish: the scripts make the commander.
        spdlog::debug("ArmyInitializePrebuiltUnits called for army: {}",
                      lua_tostring(L, 1) ? lua_tostring(L, 1) : "(nil)");
        return 0;
    });
    state.register_function("SetArmyUnitCap", l_SetArmyUnitCap);
    state.register_function("GetArmyUnitCap", l_GetArmyUnitCap);
    state.register_function("GetArmyUnitCostTotal", l_GetArmyUnitCostTotal);
    state.register_function("SetArmyOutOfGame", l_SetArmyOutOfGame);
    // The game is not reported anywhere.
    state.register_function("SubmitXMLArmyStats", l_SubmitXMLArmyStats);
    state.register_function("SetIgnorePlayableRect", l_SetIgnorePlayableRect);
    state.register_function("SetArmyEconomy", l_SetArmyEconomy);
    state.register_function("SetArmyColor", l_SetArmyColor);
    state.register_function("ChangeUnitArmy", l_ChangeUnitArmy);
    // The second argument is a category, or a name.
    state.register_function("AddBuildRestriction", [](lua_State* L) -> int {
        auto* sim = get_sim(L);
        if (!sim) return 0;
        i32 army = resolve_army(L, 1, sim);
        if (army < 0) return 0;
        const std::string expression = osc::lua::category_expression(L, 2);
        if (expression.empty()) return 0;
        auto* brain = sim->get_army(army);
        if (brain) brain->add_build_restriction(expression);
        refresh_army_ui(*sim, army);
        return 0;
    });
    state.register_function("RemoveBuildRestriction", [](lua_State* L) -> int {
        auto* sim = get_sim(L);
        if (!sim) return 0;
        i32 army = resolve_army(L, 1, sim);
        if (army < 0) return 0;
        const std::string expression = osc::lua::category_expression(L, 2);
        if (expression.empty()) return 0;
        auto* brain = sim->get_army(army);
        if (brain) brain->remove_build_restriction(expression);
        refresh_army_ui(*sim, army);
        return 0;
    });

    state.register_function("Damage", l_Damage);
    state.register_function("DamageArea", l_DamageArea);
    state.register_function("DamageRing", l_DamageRing);
    state.register_function("MetaImpact", l_MetaImpact);

    state.register_function("IssueMove", l_IssueMove);
    state.register_function("IsCommandDone", l_IsCommandDone);
    state.register_function("IssueAggressiveMove", l_IssueAggressiveMove);
    state.register_function("IssuePatrol", l_IssuePatrol);
    state.register_function("IssueAttack", l_IssueAttack);
    state.register_function("IssueFormMove", l_IssueFormMove);
    state.register_function("IssueFormAggressiveMove", l_IssueFormAggressiveMove);
    state.register_function("IssueFormAttack", l_IssueFormAttack);
    state.register_function("IssueFormPatrol", l_IssueFormPatrol);
    state.register_function("IssueGuard", l_IssueGuard);
    // Retail creates the same command type 15.
    state.register_function("IssueFactoryAssist", l_IssueFactoryAssist);
    state.register_function("IssueCapture", l_IssueCapture);
    state.register_function("IssueReclaim", l_IssueReclaim);
    state.register_function("IssueRepair", l_IssueRepair);
    state.register_function("IssueBuildFactory", l_IssueBuildFactory);
    state.register_function("IssueBuildMobile", l_IssueBuildMobile);
    state.register_function("IssueClearCommands", l_IssueClearCommands);
    state.register_function("IssueStop", l_IssueStop);
    state.register_function("IssueMoveOffFactory", l_IssueMoveOffFactory);
    state.register_function("IssueFactoryRallyPoint", l_IssueFactoryRallyPoint);
    state.register_function("IssueClearFactoryCommands", l_IssueClearFactoryCommands);
    state.register_function("IssueTransportLoad", l_IssueTransportLoad);
    state.register_function("IssueTransportUnload", l_IssueTransportUnload);
    state.register_function("IssueTransportUnloadSpecific", l_IssueTransportUnloadSpecific);
    state.register_function("IssueFerry", l_IssueFerry);
    state.register_function("IssueNuke", l_IssueNuke);
    state.register_function("IssueTactical", l_IssueTactical);
    state.register_function("IssueSiloBuildNuke", l_IssueSiloBuildNuke);
    state.register_function("IssueSiloBuildTactical", l_IssueSiloBuildTactical);
    state.register_function("IssueOverCharge", l_IssueOverCharge);
    state.register_function("IssueSacrifice", l_IssueSacrifice);
    state.register_function("IssueTeleport", l_IssueTeleport);
    state.register_function("IssueUpgrade", l_IssueUpgrade);
    state.register_function("IssueTeleportToBeacon", l_IssueTeleportToBeacon);
    state.register_function("IssuePause", l_IssuePlain<sim::CommandType::Pause>); // exe 0x006f86d0
    state.register_function("IssueKillSelf", l_IssuePlain<sim::CommandType::KillSelf>); // 0x006fd9d0
    state.register_function("IssueDestroySelf", l_IssuePlain<sim::CommandType::DestroySelf>); // 0x006fdb50
    state.register_function("IssueScript", l_IssueScript);
    state.register_function("IssueDive", l_IssueDive);
    state.register_function("NotifyUpgrade", l_NotifyUpgrade);

    state.register_function("GetUnitsInRect", l_GetUnitsInRect);
    state.register_function("GetReclaimablesInRect", l_GetReclaimablesInRect);
    state.register_function("GetUnitBlueprintByName", l_GetUnitBlueprintByName);
    state.register_function("FlushIntelInRect", l_FlushIntelInRect);

    // In this state as well, because Localization.lua is loaded in both. Retail's do nothing
    // here; the sound manager is the same one.
    state.register_function("AudioSetLanguage", l_AudioSetLanguage);

    state.register_function("EndGame", [](lua_State* L) -> int {
        auto* sim = get_sim(L);
        if (sim) {
            sim->set_game_ended(true);
            spdlog::info("Game over: the scripts ended the game at tick {}",
                         sim->tick_count());
        }
        return 0;
    });
    // GetVersion comes from register_blueprint_bindings.
    state.register_function("GetMapSize", [](lua_State* L) -> int {
        auto* sim = get_sim(L);
        if (sim && sim->terrain()) {
            lua_pushnumber(L, sim->terrain()->map_width());
            lua_pushnumber(L, sim->terrain()->map_height());
        } else {
            lua_pushnumber(L, 512);
            lua_pushnumber(L, 512);
        }
        return 2;
    });
    // SpecFootprints is only needed where blueprints are loaded.
    state.register_function("BlueprintLoaderUpdateProgress", stub_noop);
    state.register_function("ShouldCreateInitialArmyUnits", l_ShouldCreateInitialArmyUnits);

    lua_pushstring(L, "us");
    lua_setglobal(L, "__language");

    // HasLocalizedVO(language): is there such a folder?
    state.register_function("HasLocalizedVO", l_HasLocalizedVO);

    state.register_function("GpgNetSend", stub_noop);
    state.register_function("SessionIsActive", l_SessionIsActive);
    state.register_function("SessionIsMultiplayer", l_sim_SessionIsMultiplayer);
    state.register_function("SessionIsReplay", l_sim_SessionIsReplay);
    state.register_function("SessionGetScenarioInfo", l_SessionGetScenarioInfo);
    // The number of whoever sent the message that is being worked on, from 1; nil for nobody (exe
    // 0x00752b50). At their own machine SessionGetLocalCommandSource gives the same.
    state.register_function("GetCurrentCommandSource", [](lua_State* L) -> int {
        const auto* sim = get_sim(L);
        if (sim && sim->current_source() != sim::kNoSource) lua_pushnumber(L, sim->current_source() + 1);
        else lua_pushnil(L);
        return 1;
    });

    // Real time, see l_GetSystemTimeSecondsOnlyForProfileUse.
    state.register_function("GetSystemTimeSecondsOnlyForProfileUse",
                            l_GetSystemTimeSecondsOnlyForProfileUse);

    state.register_function("InitializeArmyAI", l_InitializeArmyAI);
    state.register_function("SetArmyStart", l_SetArmyStart);
    state.register_function("GenerateArmyStart", l_GenerateArmyStart);
    state.register_function("SetArmyPlans", l_SetArmyPlans);
    state.register_function("SetArmyFactionIndex", l_SetArmyFactionIndex);
    state.register_function("SetArmyShowScore", l_SetArmyShowScore);
    state.register_function("SetArmyColorIndex", l_SetArmyColorIndex);
    state.register_function("SetArmyAIPersonality", l_SetArmyAIPersonality);
    state.register_function("SetIgnoreArmyUnitCap", l_Sim_SetIgnoreArmyUnitCap);
    state.register_function("CreateResourceDeposit", l_CreateResourceDeposit);
    state.register_function("ArmyIsCivilian", l_ArmyIsCivilian);
    state.register_function("ArmyIsOutOfGame", l_ArmyIsOutOfGame);
    state.register_function("CheatsEnabled", l_CheatsEnabled);
    state.register_function("IsBlip", l_IsBlip);

    // Game.IsRestricted(blueprint, army), which FAF asks when a unit is finished.
    {
        lua_newtable(L);
        lua_pushstring(L, "IsRestricted");
        lua_pushcfunction(L, [](lua_State* Ls) -> int {
            lua_pushboolean(Ls, 0);
            return 1;
        });
        lua_rawset(L, -3);
        lua_pushstring(L, "Game");
        lua_pushvalue(L, -2);
        lua_rawset(L, LUA_GLOBALSINDEX);
        lua_pop(L, 1);
    }

    // No mods.
    lua_newtable(L);
    lua_setglobal(L, "__active_mods");

    state.set_global_table("__modules");
    state.set_global_table("__diskwatch");
    state.set_global_table("Sync");
    state.set_global_table("UnitData");

    // With the numbers of the map if there is one. The scenario's file may have made it
    // already.
    lua_getglobal(L, "ScenarioInfo");
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushstring(L, "name");
        lua_pushstring(L, "OpenSupcom Test");
        lua_rawset(L, -3);
        lua_pushstring(L, "type");
        lua_pushstring(L, "skirmish");
        lua_rawset(L, -3);
        lua_pushstring(L, "size");
        lua_newtable(L);
        u32 w = 512, h = 512;
        if (sim.terrain()) {
            w = sim.terrain()->map_width();
            h = sim.terrain()->map_height();
        }
        lua_pushnumber(L, 1);
        lua_pushnumber(L, w);
        lua_settable(L, -3);
        lua_pushnumber(L, 2);
        lua_pushnumber(L, h);
        lua_settable(L, -3);
        lua_rawset(L, -3);
        // The whole map. Scripts of FAF read it without asking, for instance for an aircraft
        // that falls.
        lua_pushstring(L, "PlayableArea");
        lua_newtable(L);
        lua_pushnumber(L, 0); lua_rawseti(L, -2, 1);
        lua_pushnumber(L, 0); lua_rawseti(L, -2, 2);
        lua_pushnumber(L, w); lua_rawseti(L, -2, 3);
        lua_pushnumber(L, h); lua_rawseti(L, -2, 4);
        lua_rawset(L, -3);
        lua_setglobal(L, "ScenarioInfo");
    } else {
        int si_idx = lua_gettop(L);
        if (sim.terrain()) {
            lua_pushstring(L, "size");
            lua_gettable(L, si_idx);
            if (lua_istable(L, -1)) {
                int size_idx = lua_gettop(L);
                lua_pushnumber(L, 1);
                lua_pushnumber(L, sim.terrain()->map_width());
                lua_settable(L, size_idx);
                lua_pushnumber(L, 2);
                lua_pushnumber(L, sim.terrain()->map_height());
                lua_settable(L, size_idx);
            }
            lua_pop(L, 1); // size
        }
        // Only if the scenario does not have one of its own.
        lua_pushstring(L, "PlayableArea");
        lua_rawget(L, si_idx);
        if (lua_isnil(L, -1)) {
            lua_pop(L, 1);
            f32 w = 0, h = 0;
            lua_pushstring(L, "size");
            lua_gettable(L, si_idx);
            if (lua_istable(L, -1)) {
                int size_idx = lua_gettop(L);
                lua_pushnumber(L, 1);
                lua_gettable(L, size_idx);
                if (lua_isnumber(L, -1)) w = static_cast<f32>(lua_tonumber(L, -1));
                lua_pop(L, 1);
                lua_pushnumber(L, 2);
                lua_gettable(L, size_idx);
                if (lua_isnumber(L, -1)) h = static_cast<f32>(lua_tonumber(L, -1));
                lua_pop(L, 1);
            }
            lua_pop(L, 1); // size
            if (w <= 0 || h <= 0) {
                w = 512; h = 512;
                if (sim.terrain()) {
                    w = static_cast<f32>(sim.terrain()->map_width());
                    h = static_cast<f32>(sim.terrain()->map_height());
                }
            }
            lua_pushstring(L, "PlayableArea");
            lua_newtable(L);
            lua_pushnumber(L, 0); lua_rawseti(L, -2, 1);
            lua_pushnumber(L, 0); lua_rawseti(L, -2, 2);
            lua_pushnumber(L, w); lua_rawseti(L, -2, 3);
            lua_pushnumber(L, h); lua_rawseti(L, -2, 4);
            lua_rawset(L, si_idx);
        } else {
            lua_pop(L, 1); // existing PlayableArea
        }
        lua_pop(L, 1); // ScenarioInfo
    }

    // CreatePrefetchSet(): an object that does nothing, since files are not read ahead here.
    state.register_function("CreatePrefetchSet", [](lua_State* L) -> int {
        lua_newtable(L);
        lua_pushstring(L, "Update");
        lua_pushcfunction(L, [](lua_State*) -> int { return 0; });
        lua_rawset(L, -3);
        return 1;
    });

    spdlog::info("Registered sim bindings");
}

} // namespace osc::lua
