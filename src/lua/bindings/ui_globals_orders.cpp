/// What the interface asks and orders of units: the selection, commands to the simulation, the
/// construction panel, the production queue, key bindings.
#include "lua/bindings/moho_internal.hpp"
#include "lua/sync_channel.hpp"

#include "ui/build_in_hand.hpp"
#include "ui/ui_control.hpp"
#include "ui/command_mode.hpp"
#include "ui/console_var.hpp"
#include "ui/drawn_entity.hpp"
#include "ui/world_view.hpp"
#include "renderer/renderer.hpp"
#include "renderer/camera.hpp"
#include "ui/input_handler.hpp"
#include "sim/bone_data.hpp"
#include "sim/command_names.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/entity_registry.hpp"
#include "sim/unit_command.hpp"
#include "sim/sim_callback_queue.hpp"
#include "sim/army_brain.hpp"
#include "blueprints/blueprint_store.hpp"
#include "lua/factory_queue.hpp"
#include "lua/category_utils.hpp"
#include "lua/lua_value.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_callbacks.hpp"
#include "lua/lua_state.hpp"
#include "ui/keymap.hpp"
#include "core/game_state.hpp"
#include "core/front_end_data.hpp"

#include <cstdio>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <cmath>
#include <iterator>
#include <limits>
#include <tuple>

namespace osc::lua {

ui::InputHandler* get_input_handler(lua_State* L) {
    lua_pushstring(L, "__osc_input_handler");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* ih = static_cast<ui::InputHandler*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return ih;
}

osc::GameStateManager* get_game_state_mgr(lua_State* L) {
    lua_pushstring(L, "__osc_game_state_mgr");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* mgr = static_cast<osc::GameStateManager*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return mgr;
}

int l_GetSelectedUnits(lua_State* L) {
    auto* ih = get_input_handler(L);
    auto* sim = get_sim(L);
    if (!ih || !sim) {
        lua_newtable(L);
        return 1;
    }

    const auto& selected = ih->selected();
    lua_newtable(L);
    int result = lua_gettop(L);
    int idx = 1;
    for (u32 eid : selected) {
        auto* entity = sim->entity_registry().find(eid);
        if (entity && entity->is_unit() && !entity->destroyed() &&
            sim->selectable_by(*entity, ih->player_army())) {
            if (sim->recon_presentation_for(eid, ih->player_army()))
                push_recon_unit_for_ui(L, eid, ih->player_army());
            else
                push_unit_for_ui(L, entity);
            lua_rawseti(L, result, idx++);
        } else if (sim->recon_presentation_for(eid, ih->player_army())) {
            push_recon_unit_for_ui(L, eid, ih->player_army());
            lua_rawseti(L, result, idx++);
        }
    }
    return 1;
}

/// GetValidAttackingUnits(): the selected units that may be ordered to attack, by the command
/// cap that the attack button goes by as well. Empty makes the cursor show that a nuke cannot
/// go there.
int l_GetValidAttackingUnits(lua_State* L) {
    auto* ih = get_input_handler(L);
    auto* sim = get_sim(L);
    if (!ih || !sim) {
        lua_newtable(L);
        return 1;
    }
    lua_newtable(L);
    int result = lua_gettop(L);
    int idx = 1;
    for (u32 eid : ih->commanded(*sim)) {
        auto* entity = sim->entity_registry().find(eid);
        auto* unit = static_cast<sim::Unit*>(entity);
        if (!unit->has_command_cap("RULEUCC_Attack")) continue;
        push_unit_for_ui(L, entity);
        lua_rawseti(L, result, idx++);
    }
    return 1;
}

// -- A second list of selected units --
// By entity id, in the registry.

static void extra_select_push_store(lua_State* L);

std::vector<u32> extra_selected_units(lua_State* L) {
    std::vector<u32> ids;
    extra_select_push_store(L);
    lua_pushnil(L);
    while (lua_next(L, -2) != 0) {
        if (lua_type(L, -2) == LUA_TNUMBER) ids.push_back(static_cast<u32>(lua_tonumber(L, -2)));
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    std::sort(ids.begin(), ids.end());
    return ids;
}

static void extra_select_push_store(lua_State* L) {
    lua_pushstring(L, "__osc_extra_select");
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushstring(L, "__osc_extra_select");
        lua_pushvalue(L, -2);
        lua_rawset(L, LUA_REGISTRYINDEX);
    }
}

int l_AddToSessionExtraSelectList(lua_State* L) {
    auto* e = check_entity(L, 1);
    if (!e) return 0;
    extra_select_push_store(L);
    lua_pushnumber(L, static_cast<lua_Number>(e->entity_id()));
    lua_pushboolean(L, 1);
    lua_rawset(L, -3);
    return 0;
}

int l_RemoveFromSessionExtraSelectList(lua_State* L) {
    auto* e = check_entity(L, 1);
    if (!e) return 0;
    extra_select_push_store(L);
    lua_pushnumber(L, static_cast<lua_Number>(e->entity_id()));
    lua_pushnil(L);
    lua_rawset(L, -3);
    return 0;
}

int l_ClearSessionExtraSelectList(lua_State* L) {
    lua_pushstring(L, "__osc_extra_select");
    lua_newtable(L);
    lua_rawset(L, LUA_REGISTRYINDEX);
    return 0;
}

int l_GetSessionExtraSelectList(lua_State* L) {
    lua_newtable(L);
    int result = lua_gettop(L);
    extra_select_push_store(L); // store table at top
    int store_tbl = lua_gettop(L);
    auto* sim = get_sim(L);
    int out = 1;
    lua_pushnil(L);
    while (lua_next(L, store_tbl) != 0) {
        if (lua_isnumber(L, -2)) {
            auto eid = static_cast<osc::u32>(lua_tonumber(L, -2));
            if (sim) {
                auto* e = sim->entity_registry().find(eid);
                if (e && e->is_unit() && !e->destroyed()) {
                    lua_pushnumber(L, out++);
                    push_unit_for_ui(L, e);
                    lua_rawset(L, result);
                }
            }
        }
        lua_pop(L, 1); // value
    }
    lua_pop(L, 1); // store table
    return 1;
}

/// The army the local player watches, from 0; below 0 for an observer, who sees every army.
static int ui_focus_army(lua_State* L) {
    return osc::lua::focus_army(L);
}

/// GetArmyAvatars(): the commanders of the player's own army. The match begins with them
/// selected. Nil and no empty table when there are none (exe 0x008c2bbd), as at the start of a
/// mission: gamemain.lua takes the first of what it gets.
int l_GetArmyAvatars(lua_State* L) {
    auto* sim = get_sim(L);
    const int focus = ui_focus_army(L);
    if (!sim || focus < 0) {
        lua_pushnil(L);
        return 1;
    }
    lua_newtable(L);
    int result = lua_gettop(L);
    int idx = 1;
    // By ascending id: the first one is the one the camera goes to.
    for (u32 id : sim->entity_registry().ordered_unit_ids()) {
        auto* e = sim->entity_registry().find(id);
        if (!e || !e->is_unit() || e->destroyed()) continue;
        if (e->army() != focus) continue;
        auto* u = static_cast<osc::sim::Unit*>(e);
        if (u->has_category("COMMAND")) {
            push_unit_for_ui(L, u);
            lua_rawseti(L, result, idx++);
        }
    }
    if (idx == 1) lua_pushnil(L);
    return 1;
}

/// The same question as UserUnit:IsIdle.
static bool unit_is_idle(osc::sim::Unit* u) {
    return u->command_queue().empty() && !u->is_building() &&
           !u->is_being_built() && !u->is_repairing() && !u->is_capturing();
}

/// The army's idle units for which `wanted` holds. Nil and no empty table when there are none
/// (exe 0x008c2e3c), because the panel asks only whether it got something.
static int push_idle_army_units(lua_State* L, bool (*wanted)(const sim::Unit&)) {
    auto* sim = get_sim(L);
    // From 0, -1 for an observer.
    const int focus = osc::lua::focus_army(L);
    if (!sim || focus < 0) {
        lua_pushnil(L);
        return 1;
    }
    lua_newtable(L);
    int result = lua_gettop(L);

    int idx = 1;
    // By ascending id: a hotkey goes through this list one by one.
    for (u32 id : sim->entity_registry().ordered_unit_ids()) {
        auto* e = sim->entity_registry().find(id);
        if (!e || !e->is_unit() || e->destroyed() || e->army() != focus) continue;
        auto* u = static_cast<osc::sim::Unit*>(e);
        if (wanted(*u) && unit_is_idle(u)) {
            push_unit_for_ui(L, u);
            lua_rawseti(L, result, idx++);
        }
    }
    if (idx == 1) lua_pushnil(L);
    return 1;
}

sim::SimCallbackQueue* get_callback_queue(lua_State* L);

/// Of these units, those that the player may order from this screen: the watched army's, and an
/// observer none. The simulation asks again, but for the player and not for the screen
/// (SimState::take_input).
static std::vector<u32> to_command(lua_State* L, std::vector<u32> ids) {
    const auto* sim = get_sim(L);
    const i32 focus = osc::lua::focus_army(L);
    std::erase_if(ids, [&](u32 id) {
        const auto* e = sim ? sim->entity_registry().find(id) : nullptr;
        return !e || focus < 0 || e->army() != focus;
    });
    return ids;
}

/// Calls fn(unit) for each living unit in the list that the player commands.
template <typename F>
static void for_each_unit_in_list(lua_State* L, int idx, F&& fn) {
    if (!lua_istable(L, idx)) return;
    int n = luaL_getn(L, idx);
    for (int i = 1; i <= n; i++) {
        lua_rawgeti(L, idx, i);
        if (auto* u = check_unit(L, -1); u && !u->destroyed() && players_own(L, *u)) fn(u);
        lua_pop(L, 1);
    }
}

/// GetIsPaused(units): is any of them paused?
int l_GetIsPaused(lua_State* L) {
    bool any = false;
    for_each_unit_in_list(L, 1, [&](sim::Unit* u) {
        if (u->is_paused()) any = true;
    });
    lua_pushboolean(L, any ? 1 : 0);
    return 1;
}

/// SetPaused(units, paused)
int l_SetPaused(lua_State* L) {
    // Only sent: the simulation pauses them on a tick, and their scripts see to the rest.
    std::vector<u32> ids;
    for_each_unit_in_list(L, 1,
                          [&](sim::Unit* u) { ids.push_back(u->entity_id()); });
    queue_process_info(L, std::move(ids), "SetPaused",
                       lua_toboolean(L, 2) != 0 ? "true" : "false");
    return 0;
}

/// Retail's ProcessInfoPair(entity, key, value): how the interface changes a mode of a unit. It
/// takes the way of the orders and is applied on a tick (exe 0x00750110), in sim_input.cpp.
void queue_process_info(lua_State* L, std::vector<u32> ids, const char* key,
                        const std::string& value) {
    auto* queue = get_callback_queue(L);
    ids = to_command(L, std::move(ids));
    if (!queue || ids.empty()) return;
    queue->push({.unit_ids = std::move(ids), .what = sim::SimInput::ProcessInfo{key, value}});
}

/// ERuleBPUnitToggleCaps, in bit order (0x00526bc2). The index is the script
/// bit, which is also orders.lua's `extraInfo` for the button.
static const char* const kToggleCaps[] = {
    "RULEUTC_ShieldToggle",  "RULEUTC_WeaponToggle",
    "RULEUTC_JammingToggle", "RULEUTC_IntelToggle",
    "RULEUTC_ProductionToggle", "RULEUTC_StealthToggle",
    "RULEUTC_GenericToggle", "RULEUTC_SpecialToggle",
    "RULEUTC_CloakToggle"};

/// Does `u` have the toggle for script bit `bit`? Both globals below skip a
/// unit without it (UnitAttributes+0x64).
static bool has_script_bit_toggle(const sim::Unit& u, i32 bit) {
    return bit >= 0 && bit < static_cast<i32>(std::size(kToggleCaps)) &&
           u.has_toggle_cap(kToggleCaps[bit]);
}

/// GetScriptBit(units, bit) → bool: does any unit that has the toggle have
/// the bit set? (exe 0x008c19c0)
int l_GetScriptBit(lua_State* L) {
    const i32 bit = static_cast<i32>(luaL_checknumber(L, 2));
    bool any = false;
    for_each_unit_in_list(L, 1, [&](sim::Unit* u) {
        any |= has_script_bit_toggle(*u, bit) && u->get_script_bit(bit);
    });
    lua_pushboolean(L, any ? 1 : 0);
    return 1;
}

/// ToggleScriptBit(units, bit, curState) (exe 0x008c1c10). `curState` is the
/// state being LEFT: only the units whose bit equals it are toggled, which is
/// how a mixed selection ends up in one state.
int l_ToggleScriptBit(lua_State* L) {
    const i32 bit = static_cast<i32>(luaL_checknumber(L, 2));
    const bool current = lua_toboolean(L, 3) != 0;
    std::vector<u32> ids;
    for_each_unit_in_list(L, 1, [&](sim::Unit* u) {
        if (has_script_bit_toggle(*u, bit) && u->get_script_bit(bit) == current)
            ids.push_back(u->entity_id());
    });
    queue_process_info(L, std::move(ids), "ToggleScriptBit",
                       std::to_string(bit));
    return 0;
}

/// SetAutoMode(units, on) (exe 0x008c0b90).
int l_SetAutoMode(lua_State* L) {
    std::vector<u32> ids;
    for_each_unit_in_list(L, 1,
                          [&](sim::Unit* u) { ids.push_back(u->entity_id()); });
    queue_process_info(L, std::move(ids), "SetAutoMode",
                       lua_toboolean(L, 2) ? "true" : "false");
    return 0;
}

/// GetIsAutoMode(units) → bool. Despite its help text ("anyone in the list")
/// the exe (0x008c09d0) answers false at the first unit that is NOT in auto
/// mode and true otherwise.
int l_GetIsAutoMode(lua_State* L) {
    bool all = true;
    for_each_unit_in_list(L, 1, [&](sim::Unit* u) { all &= u->auto_mode(); });
    lua_pushboolean(L, all ? 1 : 0);
    return 1;
}

/// GetIsAutoSurfaceMode(units): surfacing by itself is not done here, so never.
int l_GetIsAutoSurfaceMode(lua_State* L) { lua_pushboolean(L, 0); return 1; }

/// GetIsSubmerged(units) → -1 all on the Sub layer / 1 none / 0 mixed or
/// empty (exe 0x008c0d90: the layer is compared with LAYER_Sub alone, so a
/// unit walking on the seabed is not submerged).
int l_GetIsSubmerged(lua_State* L) {
    int state = 0;
    bool first = true, mixed = false;
    for_each_unit_in_list(L, 1, [&](sim::Unit* u) {
        const int s = u->layer() == "Sub" ? -1 : 1;
        if (first) state = s;
        else mixed |= s != state;
        first = false;
    });
    lua_pushnumber(L, mixed ? 0 : state);
    return 1;
}

static void announce_order(lua_State* L, const std::string& command, const std::vector<u32>& units, bool clear,
                           const char* blueprint = "", LuaValue params = LuaValue{});

/// IssueDockCommand(clear): the selected aircraft go to the pads nearest to them,
/// each pad gets its share of them (DLL 0x10407150).
int l_IssueDockCommand(lua_State* L) {
    auto* ih = get_input_handler(L);
    auto* sim = get_sim(L);
    auto* queue = get_callback_queue(L);
    if (!ih || !sim || !queue || ih->player_army() < 0) return 0;
    const bool clear = lua_toboolean(L, 1) != 0;

    std::vector<u32> docking;
    f32 x = 0, z = 0;
    for (u32 id : ih->commanded(*sim)) {
        const auto& unit = static_cast<const sim::Unit&>(*sim->entity_registry().find(id));
        if (!unit.has_command_cap("RULEUCC_Dock")) continue;
        // From where they will be: at the end of their orders, unless those go.
        const auto& orders = unit.command_queue();
        const auto& from = clear || orders.empty() ? unit.position() : orders.back().target_pos;
        x += from.x;
        z += from.z;
        docking.push_back(id);
    }
    if (docking.empty()) return 0;
    std::sort(docking.begin(), docking.end());
    x /= static_cast<f32>(docking.size());
    z /= static_cast<f32>(docking.size());

    struct Pad { f32 away2; u32 id; i32 places; };
    std::vector<Pad> pads;
    bool any = false;
    for (u32 id : sim->entity_registry().ordered_unit_ids(ih->player_army())) {
        const auto* e = sim->entity_registry().find(id);
        if (!e || e->destroyed() || e->is_killed()) continue;
        const auto& pad = static_cast<const sim::Unit&>(*e);
        if (pad.is_being_built() || !pad.has_category("AIRSTAGINGPLATFORM")) continue;
        any = true;
        if (pad.layer() == "Sub" || pad.layer() == "Seabed" || pad.busy() || !pad.command_queue().empty()) continue;
        const i32 places = pad.storage_slots() > 0 ? pad.storage_slots() - static_cast<i32>(pad.cargo_ids().size())
                                                   : pad.docking_slots();
        const f32 dx = pad.position().x - x, dz = pad.position().z - z;
        if (places > 0) pads.push_back({dx * dx + dz * dz, id, places});
    }
    if (pads.empty()) {
        queue_process_info(L, {docking.front()}, any ? "PlayBusyStagingPlatformsVO" : "PlayNoStagingPlatformsVO", "play");
        return 0;
    }
    std::sort(pads.begin(), pads.end(),
              [](const Pad& a, const Pad& b) { return std::tie(a.away2, a.id) < std::tie(b.away2, b.id); });

    const auto send = [&](std::vector<u32> ids, u32 pad) {
        sim::UnitCommand order{};
        order.type = sim::CommandType::Dock;
        order.target_id = pad;
        queue->push({.unit_ids = ids, .what = sim::SimInput::Order{order, clear}});
        announce_order(L, "Dock", ids, clear);
    };
    const i32 count = static_cast<i32>(docking.size());
    if (count <= pads.front().places) {
        send(std::move(docking), pads.front().id);
        return 0;
    }
    // Too many for the nearest: those not a hundred further away than it take them
    // in proportion to their places.
    const f32 reach = std::sqrt(pads.front().away2) + 100;
    std::erase_if(pads, [&](const Pad& p) { return p.away2 >= reach * reach; });
    i32 places = 0;
    for (const auto& p : pads) places += p.places;
    const f32 share = std::max(1.f, static_cast<f32>(count) / static_cast<f32>(places));
    size_t next = 0;
    for (const auto& p : pads) {
        const auto n = static_cast<size_t>(std::ceil(static_cast<f32>(p.places) * share));
        const size_t end = std::min(docking.size(), next + n);
        if (next == end) break;
        send({docking.begin() + static_cast<std::ptrdiff_t>(next), docking.begin() + static_cast<std::ptrdiff_t>(end)}, p.id);
        next = end;
    }
    return 0;
}
/// SetAutoSurfaceMode(...): surfacing by itself is not done here.
int l_SetAutoSurfaceMode(lua_State* L) { (void)L; return 0; }

/// GetIdleEngineers()
int l_GetIdleEngineers(lua_State* L) {
    // What UserUnit's constructor calls an engineer (EXE 0x8c558f..0x8c567d).
    return push_idle_army_units(L, [](const sim::Unit& u) {
        return u.has_category("ENGINEER") && !u.has_category("COMMAND") &&
               !u.has_category("SCOUT") && !u.has_category("UNTARGETABLE");
    });
}

/// GetIdleFactories()
int l_GetIdleFactories(lua_State* L) {
    // And a factory: one that stands (0x8c54f4..0x8c5565).
    return push_idle_army_units(L, [](const sim::Unit& u) {
        return u.has_category("FACTORY") && u.has_category("STRUCTURE");
    });
}

/// GetAssistingUnitsList(units): always empty, for that is not worked out yet.
int l_GetAssistingUnitsList(lua_State* L) {
    lua_newtable(L);
    return 1;
}

void push_selected_units_for_ui(lua_State* L) {
    l_GetSelectedUnits(L);
}

/// A unit that the local player may have selected: alive and in sight. An enemy's may be
/// selected and looked at, and only orders to it are not sent (to_command). An
/// observer may select anyone.
static bool ui_selectable(lua_State* L, osc::sim::SimState* sim, u32 eid) {
    if (!sim) return true; // no sim to validate against (tests/front-end)
    return sim->selectable_by_id(eid, ui_focus_army(L));
}

int l_SelectUnits(lua_State* L) {
    auto* ih = get_input_handler(L);
    auto* sim = get_sim(L);
    if (!ih) return 0;
    std::set<u32> new_sel;
    // SelectUnits(nil) lets go of everything (EXE 0x008c3790): Esc does that.
    int n = lua_istable(L, 1) ? luaL_getn(L, 1) : 0;
    for (int i = 1; i <= n; i++) {
        lua_rawgeti(L, 1, i);
        if (lua_istable(L, -1)) {
            const u32 eid = handle_entity_id(L, -1);
            if (eid && (!sim || ui_selectable(L, sim, eid))) new_sel.insert(eid);
        }
        lua_pop(L, 1); // unit table
    }
    ih->set_selected(new_sel);
    return 0;
}

int l_AddSelectUnits(lua_State* L) {
    auto* ih = get_input_handler(L);
    auto* sim = get_sim(L);
    if (!ih || !lua_istable(L, 1)) return 0;

    auto sel = ih->selected(); // copy
    int n = luaL_getn(L, 1);
    for (int i = 1; i <= n; i++) {
        lua_rawgeti(L, 1, i);
        if (lua_istable(L, -1)) {
            const u32 eid = handle_entity_id(L, -1);
            if (eid && (!sim || ui_selectable(L, sim, eid))) sel.insert(eid);
        }
        lua_pop(L, 1);
    }
    ih->set_selected(sel);
    return 0;
}

// -- Selecting by category, and zooming to units --

/// The main world view, or null.
static ui::WorldView* registry_world_view(lua_State* L) {
    lua_pushstring(L, "__osc_world_view");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* wv = static_cast<ui::WorldView*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return wv;
}

/// UISelectionByCategory(expression, addToCurSel, inViewFrustum, nearestToMouse, mustBeIdle).
/// The expression is read as ParseEntityCategory reads one (exe 0x0086bf92), so "AIR + MOBILE"
/// is what is both. Returns nothing: the callers look at the selection afterwards.
int l_UISelectionByCategory(lua_State* L) {
    CategorySelection args;
    args.expression = luaL_optstring(L, 1, "");
    args.add     = lua_toboolean(L, 2) != 0;
    args.in_view = lua_toboolean(L, 3) != 0;
    args.nearest = lua_toboolean(L, 4) != 0;
    args.idle    = lua_toboolean(L, 5) != 0;
    select_units_by_category(L, args);
    return 0;
}

/// The world box retail frames an entity by: its mesh bounds, or its origin
/// when it has no mesh (0x00474600 is the empty box retail substitutes).
static std::array<osc::Vector3, 2> camera_box(const ui::WorldView* wv,
                                              const osc::sim::Entity& e) {
    const renderer::RenderTransformInterpolator empty_history;
    const auto& transforms = wv && wv->renderer()
        ? wv->renderer()->render_transforms() : empty_history;
    const auto* mesh = e.bone_data();
    return mesh && mesh->has_mesh_bounds
        ? ui::drawn_bounds(transforms, e, mesh->mesh_min, mesh->mesh_max,
                                    mesh->model_scale)
        : ui::drawn_bounds(transforms, e, {}, {}, 1);
}

/// The main view's, or the renderer's before there is a view.
static renderer::Camera* main_camera(lua_State* L) {
    auto* wv = registry_world_view(L);
    if (wv && wv->camera()) return wv->camera();
    auto* r = get_renderer(L);
    return r ? &r->camera() : nullptr;
}

/// `+goto` (exe 0x0086c2cb). `ids` is the new selection, not applied yet. Without `+idle` the
/// camera moves to the box around the units, one unit with cam_EntityBoxExpand added. With
/// `+idle` it depends on how often it is pressed (0x0086b170): first only select, then to the
/// unit at the present zoom, then to its box, and then those two in turn.
static void goto_category_selection(lua_State* L, osc::sim::SimState& sim,
                                    const std::set<u32>& ids, bool idle) {
    auto* wv = registry_world_view(L);
    auto* cam = main_camera(L);
    if (!cam || ids.empty()) return;

    auto frame = [&](const std::set<u32>& units, f32 pad) {
        f32 x0 = 0, z0 = 0, x1 = 0, z1 = 0;
        bool any = false;
        for (u32 id : units) {
            const auto* e = sim.entity_registry().find(id);
            if (!e) continue;
            const auto box = camera_box(wv, *e);
            x0 = any ? std::min(x0, box[0].x) : box[0].x;
            z0 = any ? std::min(z0, box[0].z) : box[0].z;
            x1 = any ? std::max(x1, box[1].x) : box[1].x;
            z1 = any ? std::max(z1, box[1].z) : box[1].z;
            any = true;
        }
        if (!any) return;
        cam->target_box(x0 - pad, z0 - pad, x1 + pad, z1 + pad);
    };

    if (!idle) {
        // 20 is the original value of the variable (0x00fb7ec8).
        frame(ids, ids.size() == 1
                       ? ui::console_var_float("cam_EntityBoxExpand", 20.0f)
                       : 0.0f);
        return;
    }

    static int stage = 0;
    static std::set<u32> remembered;
    const auto* ih = get_input_handler(L);
    if (stage != 0 && ih && ih->selected() != remembered) stage = 0;
    switch (stage) {
    case 0:
        remembered = ids;
        stage = 1;
        break;
    case 1:
        if (const auto* e = sim.entity_registry().find(*ids.begin()))
            cam->target_location(e->position().x, e->position().z);
        stage = 2;
        break;
    default:
        frame({*ids.begin()}, 0.0f);
        stage = 1;
        break;
    }
}

void select_units_by_category(lua_State* L, const CategorySelection& args) {
    auto* ih = get_input_handler(L);
    auto* sim = get_sim(L);
    if (!ih || !sim) return;

    // Parsed once; the category stays on the stack.
    push_parsed_category(L, args.expression.c_str());
    const int cat_idx = lua_gettop(L);

    auto* wv = (args.in_view || args.nearest) ? registry_world_view(L) : nullptr;
    auto* r = get_renderer(L);
    if (wv && r) wv->set_viewport(r->ui_width(), r->ui_height());

    // `nearest`: from the place under the mouse, on the map.
    f32 cx = 0, cy = 0, cz = 0;
    bool have_cursor = false;
    if (args.nearest && wv) {
        f32 mx = 0, my = 0;
        if (r) {
            mx = static_cast<f32>(r->ui_dispatch().mouse_x());
            my = static_cast<f32>(r->ui_dispatch().mouse_y());
        }
        have_cursor = wv->get_mouse_world_pos(mx, my, cx, cy, cz);
    }

    const int focus = ui_focus_army(L);

    std::set<u32> matched;
    u32 nearest_id = 0;
    f32 nearest_d2 = 0;

    // By id, so that the same call selects the same units.
    for (u32 id : sim->entity_registry().ordered_unit_ids()) {
        auto* e = sim->entity_registry().find(id);
        if (!e || !e->is_unit() || e->destroyed()) continue;
        // Only one's own army's, as in retail.
        if (focus >= 0 && e->army() != focus) continue;
        auto* u = static_cast<sim::Unit*>(e);
        if (!ui::unit_selectable(*u)) continue;
        if (args.idle && (u->busy() || !unit_is_idle(u))) continue;
        if (!unit_matches_category(L, cat_idx, u->categories())) continue;
        if (args.exclude_engineers &&
            (u->has_category("ENGINEER") || u->has_category("COMMAND")))
            continue;

        const auto pos = u->position();
        if (args.in_view && wv) {
            f32 sx = 0, sy = 0;
            if (!wv->project(pos.x, pos.y, pos.z, sx, sy)) continue;
            if (sx < 0 || sy < 0 ||
                sx > static_cast<f32>(wv->viewport_width()) ||
                sy > static_cast<f32>(wv->viewport_height()))
                continue;
        }
        if (args.nearest) {
            // With no place under the mouse it is the first match.
            const f32 dx = pos.x - cx, dy = pos.y - cy, dz = pos.z - cz;
            const f32 d2 = have_cursor ? dx * dx + dy * dy + dz * dz : 0.0f;
            if (nearest_id == 0 || d2 < nearest_d2) {
                nearest_id = id;
                nearest_d2 = d2;
            }
            continue;
        }
        // Only the many-unit form skips a unit an upgrade is replacing
        // (IsUnitState(0x25) at the add, 0x0086be90).
        if (u->has_unit_state("BeingUpgraded")) continue;
        matched.insert(id);
    }
    if (nearest_id != 0) matched.insert(nearest_id);

    lua_pop(L, 1); // category table

    if (args.add)
        matched.insert(ih->selected().begin(), ih->selected().end());
    if (args.go_to) goto_category_selection(L, *sim, matched, args.idle);
    ih->set_selected(matched);
}

void select_all_of_selected_kinds(lua_State* L) {
    // EXE 0x86bc00. It looks through the whole map, for all that the help of the
    // command says "in view".
    auto* ih = get_input_handler(L);
    auto* sim = get_sim(L);
    if (!ih || !sim) return;
    std::set<std::string> kinds;
    for (u32 id : ih->selected())
        if (const auto* e = sim->entity_registry().find(id)) kinds.insert(e->blueprint_id());
    std::set<u32> all;
    for (u32 id : sim->entity_registry().ordered_unit_ids()) {
        const auto* e = sim->entity_registry().find(id);
        if (!e || !e->is_unit() || e->destroyed() || e->army() != ui_focus_army(L)) continue;
        const auto& unit = static_cast<const sim::Unit&>(*e);
        if (kinds.contains(unit.blueprint_id()) && ui::unit_selectable(unit) && !unit.has_category("WALL") &&
            !unit.has_unit_state("BeingUpgraded"))
            all.insert(id);
    }
    ih->set_selected(all);
}

/// UIZoomTo(units, [seconds]): the main camera to all of them, with 20 ogrids to
/// each side (EXE 0x86ce20). It is how both games begin a match, one second long.
int l_UIZoomTo(lua_State* L) {
    auto* cam = main_camera(L);
    if (!cam || !lua_istable(L, 1)) return 0;
    constexpr f32 AROUND = 20.0f; // 0xe4cea8
    f32 x0 = 0, z0 = 0, x1 = 0, z1 = 0;
    bool any = false;
    for (int i = 1, n = luaL_getn(L, 1); i <= n; ++i) {
        lua_rawgeti(L, 1, i);
        if (const auto* unit = check_unit(L, -1)) {
            const auto at = unit->position();
            x0 = any ? std::min(x0, at.x) : at.x;
            z0 = any ? std::min(z0, at.z) : at.z;
            x1 = any ? std::max(x1, at.x) : at.x;
            z1 = any ? std::max(z1, at.z) : at.z;
            any = true;
        }
        lua_pop(L, 1);
    }
    if (any)
        cam->target_box(x0 - AROUND, z0 - AROUND, x1 + AROUND, z1 + AROUND, static_cast<f32>(lua_tonumber(L, 2)));
    return 0;
}

/// UISelectAndZoomTo(unit, [seconds]): selects this one unit and brings the camera to it, with
/// cam_EntityBoxExpand to each side (exe 0x0086cd4b). The scripts rely on the selection having
/// changed at once.
int l_UISelectAndZoomTo(lua_State* L) {
    auto* unit = check_unit(L, 1);
    if (!unit) return 0;

    if (auto* ih = get_input_handler(L)) {
        std::set<u32> sel;
        sel.insert(unit->entity_id());
        ih->set_selected(sel);
    }
    if (auto* cam = main_camera(L)) {
        const auto box = camera_box(registry_world_view(L), *unit);
        const f32 pad = ui::console_var_float("cam_EntityBoxExpand", 20.0f);
        cam->target_box(box[0].x - pad, box[0].z - pad, box[1].x + pad, box[1].z + pad,
                        static_cast<f32>(lua_tonumber(L, 2)));
    }
    return 0;
}

int l_ValidateUnitsList(lua_State* L) {
    lua_newtable(L);
    const int result = lua_gettop(L);
    if (!lua_istable(L, 1)) return 1;

    int out_idx = 1;
    const int n = luaL_getn(L, 1);
    for (int i = 1; i <= n; i++) {
        lua_rawgeti(L, 1, i);
        const auto* e = check_entity(L, -1);
        if (e && !e->destroyed())
            lua_rawseti(L, result, out_idx++); // the caller's own table, back
        else
            lua_pop(L, 1);
    }
    return 1;
}

// -- From the interface to the simulation --

sim::SimCallbackQueue* get_callback_queue(lua_State* L) {
    lua_pushstring(L, "__osc_sim_callback_queue");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* q = static_cast<sim::SimCallbackQueue*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return q;
}

// SimCallback({Func, Args}, addUnitSelection): puts it in the queue for the simulation.
int l_SimCallback(lua_State* L) {
    auto* queue = get_callback_queue(L);
    if (!queue || !lua_istable(L, 1)) return 0;

    sim::SimInput::Callback callback;

    lua_pushstring(L, "Func");
    lua_rawget(L, 1);
    if (lua_type(L, -1) == LUA_TSTRING) {
        callback.name = lua_tostring(L, -1);
    }
    lua_pop(L, 1);

    if (callback.name.empty()) return 0; // no function name = skip

    // Whatever the script passed, tables included.
    lua_pushstring(L, "Args");
    lua_rawget(L, 1);
    if (auto args = read_lua_value(L, -1)) callback.value = std::move(*args);
    lua_pop(L, 1); // pop Args value (or nil)

    std::vector<u32> units;
    if (lua_toboolean(L, 2)) {
        const auto* ih = get_input_handler(L);
        const auto* sim = get_sim(L);
        if (ih && sim) units = ih->commanded(*sim);
    }

    queue->push({.unit_ids = std::move(units), .what = std::move(callback)});
    return 0;
}

int l_GetFocusArmy(lua_State* L) {
    const int stored = osc::lua::focus_army(L);
    lua_pushnumber(L, stored >= 0 ? stored + 1 : -1);
    return 1;
}

/// SetFocusArmy(army), from 1 as GetFocusArmy answers, or -1 for all of them (exe 0x00848a30). The
/// console's command of that name counts from 0.
int l_SetFocusArmy(lua_State* L) {
    const int army = static_cast<int>(luaL_checknumber(L, 1));
    const auto* sim = get_sim(L);
    if (army != -1 && (army < 1 || (sim && static_cast<size_t>(army) > sim->army_count())))
        return luaL_error(L, "SetFocusArmy: there is no army %d", army);
    osc::lua::ask_focus_army(L, army == -1 ? -1 : army - 1);
    return 0;
}

/// GetFireState(units): 0 return fire, 1 hold fire, 2 hold ground, -1 when they differ or there
/// are none.
int l_GetFireState(lua_State* L) {
    i32 state = -1;
    bool any = false, mixed = false;
    for_each_unit_in_list(L, 1, [&](const sim::Unit* u) {
        const i32 s = u->fire_state();
        if (!any) { state = s; any = true; }
        else if (state != s) mixed = true;
    });
    lua_pushnumber(L, (mixed || !any) ? -1 : state);
    return 1;
}

/// SetFireState(units, state) (exe 0x008c17c0). The state is a name such as 'HoldFire'. Only
/// sent, like every change of mode, so that all machines do it on the same tick.
int l_SetFireState(lua_State* L) {
    const char* state = lua_tostring(L, 2);
    std::vector<u32> ids;
    for_each_unit_in_list(L, 1,
                          [&](sim::Unit* u) { ids.push_back(u->entity_id()); });
    queue_process_info(L, std::move(ids), "SetFireState", state ? state : "");
    return 0;
}

/// ToggleFireState(units, currentFireState): sends (current + 1) % 3 for all of them, so -1
/// becomes 0 (exe 0x008c1510). Not the method of a unit by the same name.
int l_ToggleFireState(lua_State* L) {
    if (lua_gettop(L) != 2) {
        lua_pushstring(L,
                       "ToggleFireState(units, currentFireState) expects 2 "
                       "arguments");
        lua_error(L);
        return 0;
    }
    const i32 target =
        (static_cast<i32>(lua_tonumber(L, 2)) + 1) % 3;
    std::vector<u32> ids;
    for_each_unit_in_list(L, 1,
                          [&](sim::Unit* u) { ids.push_back(u->entity_id()); });
    queue_process_info(L, std::move(ids), "SetFireState", std::to_string(target));
    return 0;
}

/// ERuleBPUnitCommandCaps, in bit order (0x00526842). RULEUCC_Script (bit 23)
/// is the enum's last real value and is not here: 0x00845c80 walks bits 0-22.
static const char* const kCommandCaps[] = {
    "RULEUCC_Move", "RULEUCC_Stop", "RULEUCC_Attack", "RULEUCC_Guard",
    "RULEUCC_Patrol", "RULEUCC_RetaliateToggle", "RULEUCC_Repair",
    "RULEUCC_Capture", "RULEUCC_Transport", "RULEUCC_CallTransport",
    "RULEUCC_Nuke", "RULEUCC_Tactical", "RULEUCC_Teleport", "RULEUCC_Ferry",
    "RULEUCC_SiloBuildTactical", "RULEUCC_SiloBuildNuke", "RULEUCC_Sacrifice",
    "RULEUCC_Pause", "RULEUCC_Overcharge", "RULEUCC_Dive", "RULEUCC_Reclaim",
    "RULEUCC_SpecialAction", "RULEUCC_Dock"};

/// Push the union of blueprint `bp_id`'s Economy.BuildableCategory entries as
/// one category. Pushes nothing and returns false when it has none.
static bool push_blueprint_buildable(lua_State* L, const std::string& bp_id) {
    const int top = lua_gettop(L);
    std::vector<std::string> terms;
    std::string key = bp_id;
    std::transform(key.begin(), key.end(), key.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    for (const char* field : {key.c_str(), "Economy", "BuildableCategory"}) {
        if (!lua_istable(L, -1)) break;
        lua_pushstring(L, field);
        lua_rawget(L, -2);
    }
    if (lua_istable(L, -1) && lua_gettop(L) == top + 4) {
        const int n = luaL_getn(L, -1);
        for (int i = 1; i <= n; ++i) {
            lua_rawgeti(L, -1, i);
            if (lua_type(L, -1) == LUA_TSTRING)
                terms.emplace_back(lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    }
    lua_settop(L, top);
    for (const auto& term : terms) {
        push_parsed_category(L, term.c_str());
        if (lua_gettop(L) == top + 1) continue;
        push_category_op(L, "union", -2, -1);
        lua_replace(L, top + 1);
        lua_settop(L, top + 1);
    }
    return !terms.empty();
}

/// The category on the stack, less these restrictions.
static void subtract_restrictions(
    lua_State* L, const std::vector<std::pair<bool, std::string>>& ops) {
    if (!push_restriction_expression(L, ops)) return;
    push_category_op(L, "difference", -2, -1);
    lua_replace(L, -3);
    lua_pop(L, 1);
}

/// GetUnitCommandData(units) -> orders, toggles, buildableCategories (exe 0x00845c80).
/// Orders and toggles are those that any of the units has, in the order of their bits, which
/// decides about places in the panel. What can be built is what all of them can build: a set of
/// blueprints and not of category names, so a commander and an engineer still share a menu. It
/// is the blueprint's, less what the army and the unit may not build. While an upgrade is
/// queued it is that of the unit to come, without the upgrade itself.
/// The result is one category, empty or not.
int l_GetUnitCommandData(lua_State* L) {
    auto* sim = get_sim(L);

    lua_newtable(L);
    const int orders = lua_gettop(L);
    lua_newtable(L);
    const int toggles = lua_gettop(L);
    push_category_name(L, ""); // matches nothing
    const int buildable = lua_gettop(L);

    std::array<bool, std::size(kCommandCaps)> has_order{};
    std::array<bool, std::size(kToggleCaps)> has_toggle{};
    bool first = true;
    // Fifty equal engineers count once.
    std::set<std::string> seen;
    using Ops = std::vector<std::pair<bool, std::string>>;

    for_each_unit_in_list(L, 1, [&](sim::Unit* u) {
        for (size_t i = 0; i < has_order.size(); ++i)
            has_order[i] = has_order[i] || u->has_command_cap(kCommandCaps[i]);
        for (size_t i = 0; i < has_toggle.size(); ++i)
            has_toggle[i] = has_toggle[i] || u->has_toggle_cap(kToggleCaps[i]);

        std::string upgrade;
        for (const auto& c : u->command_queue())
            if (c.type == sim::CommandType::Upgrade) upgrade = c.blueprint_id;
        const std::string& bp = upgrade.empty() ? u->blueprint_id() : upgrade;
        const auto* brain = sim ? sim->get_army(u->army()) : nullptr;
        const Ops none;
        const Ops& army_ops = brain ? brain->build_restrictions().ops() : none;
        const Ops& unit_ops = u->build_restrictions().ops();

        std::string key = bp + (upgrade.empty() ? "|" : "|upgrade|");
        key += std::to_string(u->army());
        for (const auto& [restrict, expression] : unit_ops)
            key += (restrict ? "|+" : "|-") + expression;
        if (!seen.insert(key).second) return;

        const int top = lua_gettop(L);
        if (push_blueprint_buildable(L, bp)) {
            subtract_restrictions(L, army_ops);
            subtract_restrictions(L, unit_ops);
            if (!upgrade.empty()) {
                push_category_name(L, upgrade.c_str());
                push_category_op(L, "difference", -2, -1);
                lua_replace(L, -3);
                lua_pop(L, 1);
            }
        } else {
            push_category_name(L, "");
        }
        if (!first) push_category_op(L, "intersection", buildable, -1);
        lua_replace(L, buildable);
        lua_settop(L, top);
        first = false;
    });

    int n = 0;
    for (size_t i = 0; i < has_order.size(); ++i) {
        if (!has_order[i]) continue;
        lua_pushstring(L, kCommandCaps[i]);
        lua_rawseti(L, orders, ++n);
    }
    n = 0;
    for (size_t i = 0; i < has_toggle.size(); ++i) {
        if (!has_toggle[i]) continue;
        lua_pushstring(L, kToggleCaps[i]);
        lua_rawseti(L, toggles, ++n);
    }
    return 3;
}

/// GetUnitCommandFromCommandCap("RULEUCC_Move") → "Move"
///
/// The name of a command button in, the name of the order it gives out
/// (0x00846410, over the mapping at 0x00827af0). The two vocabularies differ in
/// more than the prefix (Overcharge/OverCharge, SiloBuildNuke/BuildSiloNuke,
/// Transport/TransportUnloadUnits); sim/command_names.hpp holds both.
int l_GetUnitCommandFromCommandCap(lua_State* L) {
    const char* cap = luaL_checkstring(L, 1);
    if (const auto* c = sim::find_command_by_cap(cap)) {
        lua_pushstring(L, c->command);
    } else if (const auto* r = sim::find_refused_order(cap)) {
        lua_pushstring(L, r->command);
    } else {
        lua_pushstring(L, "None");
    }
    return 1;
}

/// Tell commandmode.lua of an order a script of the interface has given, as
/// the world view does of a click: FAF keeps its list of queued upgrades, and
/// drops it at a Stop, by what it hears here.
static void announce_order(lua_State* L, const std::string& command,
                           const std::vector<u32>& units, bool clear,
                           const char* blueprint, LuaValue params) {
    constexpr std::string_view kPrefix = "UNITCOMMAND_";
    ui::IssuedCommand order;
    order.type = command.starts_with(kPrefix) ? command.substr(kPrefix.size())
                                              : command;
    order.blueprint = blueprint;
    order.unit_ids = units;
    order.has_target = false;
    order.clear = clear;
    order.lua_params = std::move(params);
    ui::notify_command_issued(L, order, get_sim(L));
}

/// The two missile-building commands are no orders: each unit's silo is asked for
/// one missile more, and no script hears of it (exe 0x00847301, 0x00847b81).
static bool asks_for_missile(std::string_view cmd) {
    constexpr std::string_view kPrefix = "UNITCOMMAND_";
    if (cmd.starts_with(kPrefix)) cmd.remove_prefix(kPrefix.size());
    return cmd == "BuildSiloTactical" || cmd == "BuildSiloNuke";
}

/// IssueUnitCommand(unitList, command, [string], [clear])
int l_IssueUnitCommand(lua_State* L) {
    auto* queue = get_callback_queue(L);
    if (!queue || !lua_istable(L, 1)) return 0;
    const char* cmd_raw = luaL_checkstring(L, 2);
    std::string cmd(cmd_raw); // copy before stack ops

    // By default it takes the place of the orders there are.
    const bool clear = !lua_isboolean(L, 4) || lua_toboolean(L, 4);

    std::vector<u32> units;
    for_each_unit_in_list(L, 1, [&](sim::Unit* u) { units.push_back(u->entity_id()); });
    units = to_command(L, std::move(units));
    if (units.empty()) return 0;

    if (const auto order = order_by_name(L, cmd))
        queue->push({.unit_ids = units, .what = sim::SimInput::Order{*order, clear}});
    if (asks_for_missile(cmd)) return 0;
    announce_order(L, cmd, units, clear);
    return 0;
}

/// Send an order to the player's own of the selected units, and tell the scripts.
static void order_selection(lua_State* L, const std::string& cmd, const LuaValue& args, bool clear, LuaValue params) {
    auto* ih    = get_input_handler(L);
    auto* sim   = get_sim(L);
    auto* queue = get_callback_queue(L);
    if (!ih || !sim || !queue) return;
    const std::vector<u32> units = ih->commanded(*sim);
    if (units.empty()) return;
    if (const auto order = order_by_name(L, cmd, args))
        queue->push({.unit_ids = units, .what = sim::SimInput::Order{*order, clear}});
    if (!asks_for_missile(cmd)) announce_order(L, cmd, units, clear, "", std::move(params));
}

/// IssueCommand(command, [string], [clear]), to the selected units.
int l_IssueCommand(lua_State* L) {
    const std::string cmd = luaL_checkstring(L, 1);
    // Argument 2 is a string, or a table with more, a place for instance.
    LuaValue args, params;
    if (lua_istable(L, 2)) {
        if (auto table = read_lua_value(L, 2)) params = args = std::move(*table);
    } else if (lua_type(L, 2) == LUA_TSTRING) {
        args.set("string", std::string(lua_tostring(L, 2)));
    }
    order_selection(L, cmd, args, !lua_isboolean(L, 3) || lua_toboolean(L, 3), std::move(params));
    return 0;
}

bool console_issue_command(lua_State* L, std::string word) {
    // EXE 0x839190.
    struct Word {
        std::string_view word;
        const char* command;
        bool clear;
        bool refresh; // the selection is told to the scripts once more (0x89bf20)
    };
    static constexpr Word kWords[] = {
        {"stop", "UNITCOMMAND_Stop", true, true},
        {"pause", "UNITCOMMAND_Pause", true, true},
        {"dive", "UNITCOMMAND_Dive", true, false},
        {"silobuildtactical", "UNITCOMMAND_BuildSiloTactical", false, false},
        {"silobuildnuke", "UNITCOMMAND_BuildSiloNuke", false, false},
    };
    std::transform(word.begin(), word.end(), word.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const auto* found = std::find_if(std::begin(kWords), std::end(kWords),
                                     [&](const Word& w) { return w.word == word; });
    if (found == std::end(kWords)) return false;
    order_selection(L, found->command, {}, found->clear, {});
    auto* ih = get_input_handler(L);
    auto* sim = get_sim(L);
    if (!found->refresh || !ih || !sim) return true;
    for (u32 id : ih->selected())
        if (auto* e = sim->entity_registry().find(id)) e->request_ui_refresh();
    return true;
}

/// IssueBuildMobile(units, position, blueprint)
int l_IssueBuildMobile(lua_State* L) {
    auto* queue = get_callback_queue(L);
    if (!queue) return 0;

    std::vector<u32> units;
    for_each_unit_in_list(L, 1, [&](sim::Unit* u) { units.push_back(u->entity_id()); });
    units = to_command(L, std::move(units));
    if (units.empty() || !lua_istable(L, 2) || lua_type(L, 3) != LUA_TSTRING) return 0;

    sim::UnitCommand order{};
    order.type = sim::CommandType::BuildMobile;
    order.blueprint_id = lua_tostring(L, 3);
    f32* const place[] = {&order.target_pos.x, &order.target_pos.y, &order.target_pos.z};
    for (int i = 0; i < 3; ++i) {
        lua_rawgeti(L, 2, i + 1);
        *place[i] = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
    }
    queue->push({.unit_ids = std::move(units), .what = sim::SimInput::Order{order, /*clear_existing=*/false}});
    return 0;
}

/// IssueBlueprintCommand(command, blueprint, count [, clear]): builds and upgrades, for the
/// selected units.
int l_IssueBlueprintCommand(lua_State* L) {
    auto* ih    = get_input_handler(L);
    auto* sim   = get_sim(L);
    auto* queue = get_callback_queue(L);
    if (!ih || !sim || !queue) return 0;

    const char* cmd_raw = luaL_checkstring(L, 1);
    const char* bp_id   = luaL_checkstring(L, 2);
    const int count = lua_isnumber(L, 3) ? static_cast<int>(lua_tonumber(L, 3)) : 1;
    const bool clear = lua_isboolean(L, 4) ? (lua_toboolean(L, 4) != 0) : false;

    const std::vector<u32> units = ih->commanded(*sim);
    if (units.empty()) return 0;

    auto order = order_by_name(L, cmd_raw);
    if (order && (order->type == sim::CommandType::BuildFactory || order->type == sim::CommandType::Upgrade) &&
        *bp_id != '\0') {
        order->blueprint_id = bp_id;
        queue->push({.unit_ids = units,
                     .what = sim::SimInput::Order{*order, clear, static_cast<u32>(std::max(count, 1))}});
    } else {
        spdlog::warn("IssueBlueprintCommand ignored: command='{}' blueprint='{}'", cmd_raw, bp_id);
    }
    announce_order(L, cmd_raw, units, clear, bp_id);
    return 0;
}

int l_GetAttachedUnitsList(lua_State* L) {
    auto* sim = get_sim(L);
    lua_newtable(L);
    const int result = lua_gettop(L);
    if (!sim) return 1;

    int out_idx = 1;
    for_each_unit_in_list(L, 1, [&](const sim::Unit* unit) {
        for (u32 cargo_id : unit->cargo_ids()) {
            auto* cargo = sim->entity_registry().find(cargo_id);
            if (cargo && !cargo->destroyed() && cargo->is_unit()) {
                push_unit_for_ui(L, cargo);
                lua_rawseti(L, result, out_idx++);
            }
        }
    });
    return 1;
}

/// -- Templates --
/// A template is kept in the interface's registry in the form that scripts get: {[1]=width,
/// [2]=depth, [3..]={blueprint, number, x, z}}. GetActiveBuildTemplate gives out a copy,
/// because the scripts change what they get.
namespace {

/// Null on the stack if there is none.
void push_build_template_store(lua_State* L) {
    lua_pushstring(L, "__osc_build_template");
    lua_rawget(L, LUA_REGISTRYINDEX);
}

void clear_build_template_store(lua_State* L) {
    lua_pushstring(L, "__osc_build_template");
    lua_pushnil(L);
    lua_rawset(L, LUA_REGISTRYINDEX);
}

/// A copy of the template at `src`.
void deep_copy_build_template(lua_State* L, int src) {
    lua_newtable(L);
    const int dst = lua_gettop(L);
    for (int i = 1;; i++) {
        lua_rawgeti(L, src, i);
        if (lua_isnil(L, -1)) { lua_pop(L, 1); break; }
        if (lua_istable(L, -1)) {
            const int val = lua_gettop(L);
            lua_newtable(L);
            const int rec = lua_gettop(L);
            for (int j = 1; j <= 4; j++) {
                lua_rawgeti(L, val, j);
                lua_rawseti(L, rec, j);
            }
            lua_rawseti(L, dst, i);    // rec (top) into dst — pops it
            lua_pop(L, 1);             // the source record — popped, not leaked
        } else {
            lua_rawseti(L, dst, i);
        }
    }
}

} // namespace

BuildTemplate active_build_template(lua_State* L) {
    BuildTemplate out;
    const int top = lua_gettop(L);
    push_build_template_store(L);
    const int store = lua_gettop(L);
    const auto number = [&](int table, int i) {
        lua_rawgeti(L, table, i);
        const auto v = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        return v;
    };
    if (lua_istable(L, store)) {
        out.width = number(store, 1);
        out.depth = number(store, 2);
        for (int i = 3;; ++i) {
            lua_rawgeti(L, store, i);
            const int entry = lua_gettop(L);
            if (!lua_istable(L, entry)) break;
            lua_rawgeti(L, entry, 1);
            std::string id = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
            std::transform(id.begin(), id.end(), id.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (!id.empty()) out.buildings.push_back({id, number(entry, 3), number(entry, 4)});
            lua_settop(L, store);
        }
    }
    lua_settop(L, top);
    return out;
}

bool build_template_is_active(lua_State* L) {
    push_build_template_store(L);
    bool any = false;
    if (lua_istable(L, -1)) { // the size of it and then the buildings
        lua_rawgeti(L, -1, 3);
        any = lua_istable(L, -1);
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return any;
}

/// ClearBuildTemplates(). Also takes the building away from the cursor.
int l_ClearBuildTemplates(lua_State* L) {
    clear_build_template_store(L);
    ui::build_in_hand(L).blueprint.clear();
    return 0;
}

/// GetActiveBuildTemplate(): the template; an empty table when nothing is in it, since the
/// scripts ask table.empty() (exe 0x0084ce40).
int l_GetActiveBuildTemplate(lua_State* L) {
    push_build_template_store(L);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        return 1;
    }
    deep_copy_build_template(L, lua_gettop(L));
    lua_remove(L, -2); // the store
    return 1;
}

/// SetActiveBuildTemplate(template) (exe 0x0084d130), for a saved or a turned one.
int l_SetActiveBuildTemplate(lua_State* L) {
    if (!lua_istable(L, 1)) return 0;
    clear_build_template_store(L);
    lua_pushstring(L, "__osc_build_template");
    deep_copy_build_template(L, 1);
    lua_rawset(L, LUA_REGISTRYINDEX);
    return 0;
}

/// GenerateBuildTemplateFromSelection() (exe 0x0089c880): the selected units, sorted by a
/// number that is the entity id here, with their places relative to the first of them, and the
/// extent of all their skirts.
int l_GenerateBuildTemplateFromSelection(lua_State* L) {
    auto* ih = get_input_handler(L);
    auto* sim = get_sim(L);
    if (!ih || !sim) { clear_build_template_store(L); return 0; }

    struct Record {
        f32 x, y, z;        // y zeroed, carried because retail's record does
        u32 key;            // the sort dword
        std::string bpid;
    };
    std::vector<Record> records;

    f32 min_x = 0, min_z = 0, max_x = 0, max_z = 0;
    bool any = false;
    for (u32 eid : ih->commanded(*sim)) {
        const auto* unit = static_cast<const sim::Unit*>(sim->entity_registry().find(eid));
        const Vector3& p = unit->position();
        records.push_back(
            {p.x, 0.0f, p.z, unit->entity_id(), unit->blueprint_id()});

        const auto room = sim::read_skirt(L, unit->blueprint_id()).at(p.x, p.z);
        min_x = any ? std::min(min_x, room.x0) : room.x0;
        min_z = any ? std::min(min_z, room.z0) : room.z0;
        max_x = any ? std::max(max_x, room.x1) : room.x1;
        max_z = any ? std::max(max_z, room.z1) : room.z1;
        any = true;
    }
    if (records.empty()) return 0; // store was cleared above; GABT answers {}

    std::stable_sort(records.begin(), records.end(),
                     [](const Record& a, const Record& b) {
                         return a.key < b.key;
                     });
    const f32 ox = records.front().x, oz = records.front().z;

    clear_build_template_store(L);
    lua_pushstring(L, "__osc_build_template");
    lua_newtable(L);
    const int t = lua_gettop(L);
    lua_pushnumber(L, max_x - min_x);
    lua_rawseti(L, t, 1);
    lua_pushnumber(L, max_z - min_z);
    lua_rawseti(L, t, 2);
    for (std::size_t i = 0; i < records.size(); i++) {
        const Record& r = records[i];
        lua_newtable(L);
        const int rec = lua_gettop(L);
        lua_pushstring(L, r.bpid.c_str());
        lua_rawseti(L, rec, 1);
        lua_pushnumber(L, static_cast<f64>(r.key));
        lua_rawseti(L, rec, 2);
        lua_pushnumber(L, r.x - ox);
        lua_rawseti(L, rec, 3);
        lua_pushnumber(L, r.z - oz);
        lua_rawseti(L, rec, 4);
        lua_rawseti(L, t, static_cast<int>(i) + 3);
    }
    lua_rawset(L, LUA_REGISTRYINDEX);
    return 0;
}

/// AddCommandFeedbackBlip({MeshName | BlueprintID, TextureName, ShaderName, UniformScale,
/// Position}, seconds): the mark where a click gave an order (EXE 0x85d7d0). A blueprint
/// is a building to be: its own mesh, at its own size, whatever UniformScale says.
int l_AddCommandFeedbackBlip(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    auto* registry = get_ui_registry(L);
    const auto* sim = get_sim(L);
    const auto seconds = static_cast<f32>(luaL_checknumber(L, 2));
    if (!registry || !sim) return 0;
    const auto text = [&](const char* key) {
        lua_pushstring(L, key);
        lua_gettable(L, 1);
        const std::string value = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
        lua_pop(L, 1);
        return value;
    };
    ui::UIControlRegistry::CommandMark mark;
    mark.seconds = seconds;
    auto& mesh = mark.mesh;
    mesh.mesh_name = text("MeshName");
    if (mesh.mesh_name.empty()) mesh.blueprint_id = text("BlueprintID");
    mesh.texture_name = text("TextureName");
    mesh.shader_name = text("ShaderName");
    mesh.lod_cutoff = std::numeric_limits<f32>::max();
    mesh.lifetime = seconds * 10.0f; // ticks
    mesh.born = static_cast<f32>(sim->tick_count());
    lua_pushstring(L, "UniformScale");
    lua_gettable(L, 1);
    if (lua_isnumber(L, -1)) mesh.uniform_scale = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    lua_pushstring(L, "Position");
    lua_gettable(L, 1);
    sim::Vector3 at;
    const bool placed = read_vector3(L, lua_gettop(L), at);
    lua_pop(L, 1);
    if (!placed) return 0;
    mesh.position = {at.x, at.y, at.z};
    registry->command_marks().push_back(std::move(mark));
    return 0;
}

/// GetUnitById(id)
int l_GetUnitById(lua_State* L) {
    auto* sim = get_sim(L);
    if (!sim) { lua_pushnil(L); return 1; }

    u32 eid = static_cast<u32>(luaL_checknumber(L, 1));
    auto* entity = sim->entity_registry().find(eid);
    if (!entity || entity->destroyed()) {
        lua_pushnil(L);
        return 1;
    }

    // An enemy that is not in sight is not given out. An observer gets everything.
    if (auto* renderer = get_renderer(L);
        renderer && renderer->fog_enabled() && renderer->player_army() >= 0) {
        const u32 focus = static_cast<u32>(renderer->player_army());
        if (entity->army() != static_cast<i32>(focus) &&
            !sim->has_any_intel(entity, focus)) {
            lua_pushnil(L);
            return 1;
        }
    }

    push_unit_for_ui(L, entity);
    return 1;
}

/// IsKeyDown(key). Scripts give a name: 'Shift' is either of the two.
int l_IsKeyDown(lua_State* L) {
    auto* r = get_renderer(L);
    if (!r) { lua_pushboolean(L, 0); return 1; }

    if (lua_type(L, 1) == LUA_TSTRING) {
        std::string name = lua_tostring(L, 1);
        std::transform(name.begin(), name.end(), name.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        auto either = [&](int a, int b) {
            return r->is_key_pressed(a) || r->is_key_pressed(b);
        };
        bool down = false;
        // GLFW's codes: 340 left shift, 341 left control, 342 left alt, and 344 to 346 on the
        // right.
        if (name == "shift")     down = either(340, 344);
        else if (name == "ctrl" || name == "control")
                                 down = either(341, 345);
        else if (name == "alt")  down = either(342, 346);
        else if (name.size() == 1)
                                 down = r->is_key_pressed(std::toupper(name[0]));
        else
            spdlog::warn("IsKeyDown('{}'): unmapped key name", name);
        lua_pushboolean(L, down ? 1 : 0);
        return 1;
    }

    // For most keys the numbers are GLFW's.
    int key_code = static_cast<int>(luaL_checknumber(L, 1));
    lua_pushboolean(L, r->is_key_pressed(key_code) ? 1 : 0);
    return 1;
}

namespace {
osc::ui::KeyMapRegistry* keymap_registry(lua_State* L) {
    lua_pushstring(L, "__osc_keymap_registry");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* reg = static_cast<osc::ui::KeyMapRegistry*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return reg;
}
} // namespace

/// IN_AddKeyMapTable(keymap): installs key bindings, see KeyMapRegistry::add.
int l_IN_AddKeyMapTable(lua_State* L) {
    if (!lua_istable(L, 1)) return 0;
    if (auto* reg = keymap_registry(L)) reg->add(L, 1);
    return 0;
}

int l_IN_RemoveKeyMapTable(lua_State* L) {
    if (!lua_istable(L, 1)) return 0;
    if (auto* reg = keymap_registry(L)) reg->remove_by_keys(L, 1);
    return 0;
}

/// IN_ClearKeyMap(): removes all key bindings. The lobby calls it before it installs its own.
int l_IN_ClearKeyMap(lua_State* L) {
    if (auto* reg = keymap_registry(L)) reg->clear(L);
    return 0;
}

/// EntityCategoryGetUnitList(category) -> the blueprints of that category.
int l_ui_EntityCategoryGetUnitList(lua_State* L) {
    lua_newtable(L);
    int result = lua_gettop(L);
    int out_idx = 1;

    auto* store = lua::LuaState::get_blueprint_store(L);
    if (!store || !osc::lua::is_category(L, 1)) return 1;

    // One category, or a list of them, of which any will do.
    bool is_array = false;
    if (lua_istable(L, 1)) {
        osc::lua::push_category_field(L, 1, "__name");
        bool has_name = !lua_isnil(L, -1);
        lua_pop(L, 1);
        osc::lua::push_category_field(L, 1, "__op");
        bool has_op = !lua_isnil(L, -1);
        lua_pop(L, 1);
        if (!has_name && !has_op) {
            lua_rawgeti(L, 1, 1);
            is_array = osc::lua::is_category(L, -1);
            lua_pop(L, 1);
        }
    }

    auto entries = store->get_all(blueprints::BlueprintType::Unit);
    for (const auto* entry : entries) {
        store->push_lua_table(*entry, L);
        int bp_tbl = lua_gettop(L);

        lua_pushstring(L, "CategoriesHash");
        lua_gettable(L, bp_tbl);
        if (lua_istable(L, -1)) {
            std::unordered_set<std::string> bp_cats;
            int hash_tbl = lua_gettop(L);
            lua_pushnil(L);
            while (lua_next(L, hash_tbl) != 0) {
                if (lua_type(L, -2) == LUA_TSTRING)
                    bp_cats.insert(lua_tostring(L, -2));
                lua_pop(L, 1);
            }

            bool m = false;
            if (!is_array) {
                m = osc::lua::categories_match(L, 1, bp_cats);
            } else {
                int n = luaL_getn(L, 1);
                for (int i = 1; i <= n && !m; i++) {
                    lua_rawgeti(L, 1, i);
                    if (osc::lua::is_category(L, -1))
                        m = osc::lua::categories_match(L, -1, bp_cats);
                    lua_pop(L, 1);
                }
            }

            if (m) {
                lua_pushnumber(L, out_idx++);
                lua_pushstring(L, entry->id.c_str());
                lua_rawset(L, result);
            }
        }
        lua_pop(L, 2); // CategoriesHash + bp_table
    }
    return 1;
}

/// FilterDown keeps what matches, FilterOut the rest. The list may hold units or blueprint
/// names.
static int ui_category_filter(lua_State* L, bool keep_matches) {
    lua_newtable(L);
    int result = lua_gettop(L);
    int out_idx = 1;

    if (!osc::lua::is_category(L, 1) || !lua_istable(L, 2)) return 1;
    auto* store = lua::LuaState::get_blueprint_store(L);

    for (int i = 1; ; i++) {
        lua_rawgeti(L, 2, i);
        if (lua_isnil(L, -1)) { lua_pop(L, 1); break; }
        int entry_idx = lua_gettop(L);
        bool matches = false;

        if (lua_type(L, entry_idx) == LUA_TSTRING && store) {
            // A blueprint's name.
            const char* id = lua_tostring(L, entry_idx);
            if (const auto* be = store->find(id)) {
                store->push_lua_table(*be, L);
                int bp_tbl = lua_gettop(L);
                std::unordered_set<std::string> bp_cats;
                lua_pushstring(L, "CategoriesHash");
                lua_gettable(L, bp_tbl);
                if (lua_istable(L, -1)) {
                    int hash_tbl = lua_gettop(L);
                    lua_pushnil(L);
                    while (lua_next(L, hash_tbl) != 0) {
                        if (lua_type(L, -2) == LUA_TSTRING)
                            bp_cats.insert(lua_tostring(L, -2));
                        lua_pop(L, 1);
                    }
                }
                lua_pop(L, 1); // CategoriesHash
                if (!bp_cats.empty())
                    matches = osc::lua::categories_match(L, 1, bp_cats);
                lua_pop(L, 1); // bp table
            }
        } else if (lua_istable(L, entry_idx)) {
            // A unit.
            const auto* unit = check_unit(L, entry_idx);
            if (unit && !unit->destroyed())
                matches =
                    osc::lua::unit_matches_category(L, 1, unit->categories());
        }

        if (matches == keep_matches) {
            lua_pushnumber(L, out_idx++);
            lua_pushvalue(L, entry_idx);
            lua_rawset(L, result);
        }
        lua_pop(L, 1); // entry
    }
    return 1;
}

/// EntityCategoryContains(category, unit or blueprint name)
int l_ui_EntityCategoryContains(lua_State* L) {
    if (!osc::lua::is_category(L, 1)) {
        lua_pushboolean(L, 0);
        return 1;
    }
    bool matches = false;

    if (lua_type(L, 2) == LUA_TSTRING) {
        // A blueprint's name.
        auto* store = lua::LuaState::get_blueprint_store(L);
        const char* id = lua_tostring(L, 2);
        if (store && id) {
            if (const auto* be = store->find(id)) {
                store->push_lua_table(*be, L);
                int bp_tbl = lua_gettop(L);
                std::unordered_set<std::string> bp_cats;
                lua_pushstring(L, "CategoriesHash");
                lua_gettable(L, bp_tbl);
                if (lua_istable(L, -1)) {
                    int hash_tbl = lua_gettop(L);
                    lua_pushnil(L);
                    while (lua_next(L, hash_tbl) != 0) {
                        if (lua_type(L, -2) == LUA_TSTRING)
                            bp_cats.insert(lua_tostring(L, -2));
                        lua_pop(L, 1);
                    }
                }
                lua_pop(L, 1); // CategoriesHash
                if (!bp_cats.empty())
                    matches = osc::lua::categories_match(L, 1, bp_cats);
                lua_pop(L, 1); // bp table
            }
        }
    } else if (lua_istable(L, 2)) {
        const auto* unit = check_unit(L, 2);
        if (unit && !unit->destroyed())
            matches = osc::lua::unit_matches_category(L, 1, unit->categories());
    }

    lua_pushboolean(L, matches ? 1 : 0);
    return 1;
}

int l_ui_EntityCategoryFilterDown(lua_State* L) {
    return ui_category_filter(L, true);
}

int l_ui_EntityCategoryFilterOut(lua_State* L) {
    return ui_category_filter(L, false);
}

int l_GetBlueprintIconPath(lua_State* L) {
    const char* bp_id = luaL_checkstring(L, 1);
    auto* store = lua::LuaState::get_blueprint_store(L);
    if (store) {
        const auto* entry = store->find(bp_id);
        if (entry) {
            store->push_lua_table(*entry, L);
            if (lua_istable(L, -1)) {
                lua_pushstring(L, "Display");
                lua_rawget(L, -2);
                if (lua_istable(L, -1)) {
                    lua_pushstring(L, "IconPath");
                    lua_rawget(L, -2);
                    if (lua_type(L, -1) == LUA_TSTRING) {
                        std::string path(lua_tostring(L, -1));
                        lua_pop(L, 3); // IconPath, Display, bp table
                        lua_pushstring(L, path.c_str());
                        return 1;
                    }
                    lua_pop(L, 1); // nil IconPath
                }
                lua_pop(L, 1); // Display or nil
            }
            lua_pop(L, 1); // bp table
        }
    }
    std::string path = std::string("/textures/ui/common/icons/units/") + bp_id + "_icon.dds";
    lua_pushstring(L, path.c_str());
    return 1;
}

static lua::FactoryQueueDisplay* get_factory_queue(lua_State* L) {
    lua_pushstring(L, "__osc_factory_queue");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* fq = static_cast<lua::FactoryQueueDisplay*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return fq;
}

int l_SetCurrentFactoryForQueueDisplay(lua_State* L) {
    auto* fq = get_factory_queue(L);
    auto* unit = check_unit(L, 1);
    if (fq && unit && players_own(L, *unit)) {
        fq->set_current(L, unit);
    } else {
        if (fq) fq->clear(); // not the factory it showed before
        lua_newtable(L);
    }
    return 1;
}

int l_PeekCurrentFactoryForQueueDisplay(lua_State* L) {
    auto* fq = get_factory_queue(L);
    auto* unit = check_unit(L, 1);
    if (fq && unit && players_own(L, *unit)) {
        fq->peek(L, unit);
    } else {
        lua_newtable(L);
    }
    return 1;
}

int l_ClearCurrentFactoryForQueueDisplay(lua_State* L) {
    auto* fq = get_factory_queue(L);
    if (fq) fq->clear();
    return 0;
}

/// Changes how many builds row `index` of the queue on show has. The row names the
/// orders it is from, and the change is an order itself: the sims of all players make
/// it on one tick (IncreaseBuildCountInQueue, DLL 0x103fe94e and 0x104719c0). `count`
/// goes to one order when more are wanted, and from the last on back when fewer are.
static int change_queue_row(lua_State* L, int sign) {
    auto* sim = get_sim(L);
    auto* fq = get_factory_queue(L);
    const auto* e = sim && fq ? sim->entity_registry().find(fq->current_factory_id()) : nullptr;
    if (!e || !e->is_unit() || e->destroyed() || to_command(L, {e->entity_id()}).empty()) return 0;
    const auto builds = static_cast<const sim::Unit*>(e)->builds_of_row(
        static_cast<int>(luaL_checknumber(L, 1)));
    int left = static_cast<int>(luaL_optnumber(L, 2, 1));
    sim::UnitCommand change;
    change.type = sim::CommandType::ChangeBuilds;
    for (size_t end = builds.size(); end > 0 && left > 0;) {
        size_t first = end;
        while (first > 0 && builds[first - 1].order == builds[end - 1].order) --first;
        const int now = sign > 0 ? left : std::min(left, static_cast<int>(end - first));
        change.target_id = builds[end - 1].order;
        change.command_id = builds[end - 1].serial;
        change.target_pos.x = static_cast<f32>(sign * now);
        sim->send_input({.unit_ids = {e->entity_id()}, .what = sim::SimInput::Order{change, false}});
        left -= now;
        end = first;
    }
    return 0;
}

/// IncreaseBuildCountInQueue(index, count)
int l_IncreaseBuildCountInQueue(lua_State* L) { return change_queue_row(L, 1); }
/// DecreaseBuildCountInQueue(index, count)
int l_DecreaseBuildCountInQueue(lua_State* L) { return change_queue_row(L, -1); }

/// The table of one unit, as retail fills it for whichever unit it is about (EXE
/// 0x00847d40). Another army's unit is known by a blip: 'unknown' until it has been
/// seen, its health only while it is in sight, and never what it earns, spends or is
/// doing. Leaves nil when the player may not know of it.
static void push_unit_info(lua_State* L, sim::SimState& sim, u32 id) {
    const int focus = ui_focus_army(L);
    const auto* blip = sim.recon_presentation_for(id, focus);
    auto* entity = sim.entity_registry().find(id);
    if (entity && (!entity->is_unit() || entity->destroyed())) entity = nullptr;
    if ((!entity && !blip) || !sim.selectable_by_id(id, focus)) {
        lua_pushnil(L);
        return;
    }
    auto* unit = static_cast<sim::Unit*>(entity);
    const auto set_str = [&](const char* key, const char* val) {
        lua_pushstring(L, key);
        lua_pushstring(L, val);
        lua_rawset(L, -3);
    };
    const auto set_num = [&](const char* key, lua_Number val) {
        lua_pushstring(L, key);
        lua_pushnumber(L, val);
        lua_rawset(L, -3);
    };

    lua_newtable(L);
    const i32 owner = blip ? blip->entity_army : unit->army();
    set_num("armyIndex", owner);
    if (const auto* army = sim.get_army(owner)) {
        char color[16];
        const auto& c = army->color();
        std::snprintf(color, sizeof(color), "ff%02x%02x%02x", c[0], c[1], c[2]);
        set_str("teamColor", color);
    }
    if (blip && !blip->seen_in_vision()) {
        set_str("blueprintId", "unknown");
        return;
    }
    set_str("blueprintId", (blip ? blip->blueprint_id : unit->blueprint_id()).c_str());
    if (!blip && !unit->custom_name().empty()) set_str("customName", unit->custom_name().c_str());
    if (!blip) {
        set_num("health",    static_cast<lua_Number>(unit->health()));
        set_num("maxHealth", static_cast<lua_Number>(unit->max_health()));
    }
    if (blip || !players_own(L, *unit)) {
        for (const char* none : {"energyConsumed", "massConsumed", "energyProduced", "massProduced",
                                 "fuelRatio", "shieldRatio", "workProgress"})
            set_num(none, -1);
        for (const char* none : {"kills", "energyRequested", "massRequested", "tacticalSiloBuildCount",
                                 "tacticalSiloStorageCount", "tacticalSiloMaxStorageCount",
                                 "nukeSiloBuildCount", "nukeSiloStorageCount",
                                 "nukeSiloMaxStorageCount"})
            set_num(none, 0);
        return;
    }

    lua_pushstring(L, "entityId");
    push_entity_id(L, unit->entity_id());
    lua_rawset(L, -3);
    set_num("kills",          unit->get_stat("KILLS"));
    set_num("workProgress",   static_cast<lua_Number>(unit->work_progress()));
    set_num("shieldRatio",    static_cast<lua_Number>(unit->shield_ratio()));
    set_num("fuelRatio",      static_cast<lua_Number>(unit->fuel_ratio()));

    const auto& econ = unit->economy();
    const auto asks = unit->shown_requested(), takes = unit->shown_consumed();
    set_num("massProduced",     static_cast<lua_Number>(econ.made(econ.production_mass) +
                                                        econ.reclaim_mass));
    set_num("massConsumed",     static_cast<lua_Number>(takes[1]));
    set_num("energyProduced",   static_cast<lua_Number>(econ.made(econ.production_energy) +
                                                        econ.reclaim_energy));
    set_num("energyConsumed",   static_cast<lua_Number>(takes[0]));
    set_num("massRequested",    static_cast<lua_Number>(asks[1]));
    set_num("energyRequested",  static_cast<lua_Number>(asks[0]));

    set_num("tacticalSiloStorageCount",    static_cast<lua_Number>(unit->tactical_silo_ammo()));
    set_num("tacticalSiloMaxStorageCount", static_cast<lua_Number>(unit->tactical_silo_max()));
    set_num("nukeSiloStorageCount",        static_cast<lua_Number>(unit->nuke_silo_ammo()));
    set_num("nukeSiloMaxStorageCount",     static_cast<lua_Number>(unit->nuke_silo_max()));
    set_num("tacticalSiloBuildCount",      static_cast<lua_Number>(unit->silo_builds(false)));
    set_num("nukeSiloBuildCount",          static_cast<lua_Number>(unit->silo_builds(true)));

    lua_pushstring(L, "userUnit");
    push_unit_for_ui(L, unit);
    lua_rawset(L, -3);
}

/// GetRolloverInfo(): what there is to say about the unit under the mouse, nil
/// without one (EXE 0x008484c0). Of one's own also what it works on: `focus`, by
/// whose health the panels count the per cents, or `focusUpgrade` for what it is
/// becoming, `focusProp` for a wreck or a tree; and with none of them `guarded`,
/// whom it helps.
int l_GetRolloverInfo(lua_State* L) {
    auto* sim = get_sim(L);
    lua_pushstring(L, "__osc_hover_entity_id");
    lua_rawget(L, LUA_REGISTRYINDEX);
    const u32 id = static_cast<u32>(std::max(0.0, double{lua_tonumber(L, -1)}));
    lua_pop(L, 1);
    if (!sim || id == 0) { lua_pushnil(L); return 1; }
    // The mouse was on it in the last frame; a contact may be lost since.
    push_unit_info(L, *sim, id);
    const auto* e = sim->entity_registry().find(id);
    if (!lua_istable(L, -1) || !e || e->destroyed() || !players_own(L, *e)) return 1;

    const auto& unit = static_cast<const sim::Unit&>(*e);
    const auto& orders = unit.command_queue();
    const bool upgrades = unit.has_unit_state("Upgrading");
    const char* what = upgrades ? "focusUpgrade" : "focus";
    u32 other = focus_of(unit);
    const auto* target = other ? sim->entity_registry().find(other) : nullptr;
    if (target && !target->destroyed() && target->is_prop()) {
        lua_pushstring(L, "focusProp");
        lua_newtable(L);
        lua_pushstring(L, "blueprintId");
        lua_pushstring(L, target->blueprint_id().c_str());
        lua_rawset(L, -3);
        lua_pushstring(L, "fractionComplete");
        lua_pushnumber(L, target->fraction_complete());
        lua_rawset(L, -3);
        lua_rawset(L, -3);
        return 1;
    }
    if (!target && !orders.empty() && orders.front().type == sim::CommandType::Guard) {
        what = "guarded";
        other = orders.front().target_id;
    }
    lua_pushstring(L, what);
    push_unit_info(L, *sim, other);
    lua_rawset(L, -3);
    return 1;
}

/// FAF's GetHighlightCommand(): the order whose mark the mouse is on, or nothing
/// (FA-Binary-Patches/section/GetHighlightCommand.cpp).
int l_GetHighlightCommand(lua_State* L) {
    const auto* sim = get_sim(L);
    const auto* registry = get_ui_registry(L);
    const u64 number = registry ? registry->world_cursor().order : 0;
    const auto* order = sim ? sim->find_order(number, sim->focus_army()).order : nullptr;
    if (!order) return 0;
    lua_newtable(L);
    const auto set = [&](const char* key, f64 value) {
        lua_pushstring(L, key);
        lua_pushnumber(L, static_cast<lua_Number>(value));
        lua_rawset(L, -3);
    };
    set("commandType", sim::describe_command(*order).number);
    set("x", order->target_pos.x);
    set("y", order->target_pos.y);
    set("z", order->target_pos.z);
    set("commandId", static_cast<f64>(number));
    if (order->target_id != 0) {
        lua_pushstring(L, "targetId");
        lua_pushstring(L, std::to_string(order->target_id).c_str());
        lua_rawset(L, -3);
    }
    if (!order->blueprint_id.empty()) {
        lua_pushstring(L, "blueprintId");
        lua_pushstring(L, order->blueprint_id.c_str());
        lua_rawset(L, -3);
    }
    return 1;
}

// -- Questions about the state of the engine --

/// GetCurrentUIState(): "front-end", "game", "score" and so on.
int l_GetCurrentUIState(lua_State* L) {
    auto* mgr = get_game_state_mgr(L);
    if (mgr) {
        lua_pushstring(L, osc::game_state_to_string(mgr->current()));
    } else {
        lua_pushstring(L, "game");
    }
    return 1;
}

/// SessionIsActive(): from the beginning of loading to the score screen.
int l_SessionIsActive(lua_State* L) {
    auto* mgr = get_game_state_mgr(L);
    const bool active = mgr && (mgr->current() == osc::GameState::LOADING ||
                                mgr->current() == osc::GameState::GAME ||
                                mgr->current() == osc::GameState::SCORE);
    lua_pushboolean(L, active ? 1 : 0);
    return 1;
}

/// SessionIsGameOver(): the scripts have called EndGame(), or a replay has come to its end. Saving
/// and the like are refused then. False without a simulation.
int l_SessionIsGameOver(lua_State* L) {
    const auto* sim = get_sim(L);
    const auto* mgr = get_game_state_mgr(L);
    lua_pushboolean(L, sim && (sim->game_ended() || (mgr && mgr->game_over())));
    return 1;
}

/// WorldIsLoading() → boolean
int l_WorldIsLoading(lua_State* L) {
    auto* mgr = get_game_state_mgr(L);
    lua_pushboolean(L, mgr && mgr->current() == osc::GameState::LOADING ? 1 : 0);
    return 1;
}

/// WorldIsPlaying(): the game itself, not loading nor the score (exe 0x00893c50).
int l_WorldIsPlaying(lua_State* L) {
    auto* mgr = get_game_state_mgr(L);
    lua_pushboolean(L, mgr && mgr->current() == osc::GameState::GAME ? 1 : 0);
    return 1;
}

/// LaunchSinglePlayerSession(config): keeps the lobby's settings and tells the main loop to
/// start.
int l_LaunchSinglePlayerSession(lua_State* L) {
    if (!lua_istable(L, 1)) {
        spdlog::warn("LaunchSinglePlayerSession: expected table arg");
        return 0;
    }

    // In GameOptions; tests may have it at the top.
    std::string scenario;
    lua_pushstring(L, "GameOptions");
    lua_rawget(L, 1);
    if (lua_istable(L, -1)) {
        lua_pushstring(L, "ScenarioFile");
        lua_rawget(L, -2);
        if (lua_type(L, -1) == LUA_TSTRING) {
            scenario = lua_tostring(L, -1);
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);

    lua_pushstring(L, "ScenarioFile");
    lua_rawget(L, 1);
    if (scenario.empty() && lua_type(L, -1) == LUA_TSTRING) {
        scenario = lua_tostring(L, -1);
    }
    lua_pop(L, 1);

    if (scenario.empty()) {
        // A mission or the tutorial (SinglePlayerLaunch.lua's SetupCampaignSession): the
        // table has the scenario itself, `scenarioInfo`, and its armies in `teamInfo`.
        lua_pushstring(L, "scenarioInfo");
        lua_rawget(L, 1);
        bool tutorial = false;
        if (lua_istable(L, -1)) {
            lua_pushstring(L, "tutorial");
            lua_rawget(L, -2);
            tutorial = lua_toboolean(L, -1) != 0;
            lua_pushstring(L, "file");
            lua_rawget(L, -3);
            if (lua_type(L, -1) == LUA_TSTRING) scenario = lua_tostring(L, -1);
            lua_pop(L, 2);
        }
        lua_pop(L, 1);
        if (tutorial) {
            // The scripts have taken their menu away before they ask. serve_launch_request
            // brings it back, with the reason.
            spdlog::warn("LaunchSinglePlayerSession: the tutorial is not supported yet");
            ask_for_unsupported(L, "tutorial");
            return 0;
        }
        if (scenario.empty()) {
            spdlog::warn("LaunchSinglePlayerSession: no map in the table");
            return 0;
        }
    }

    lua_pushstring(L, "ScenarioFile");
    lua_pushstring(L, scenario.c_str());
    lua_rawset(L, 1);

    // For whoever loads the match.
    auto* fed = get_front_end_data(L);
    if (fed) fed->set(L, "sessionConfig", 1);

    // For the main loop.
    lua_pushstring(L, "__osc_launch_scenario");
    lua_pushstring(L, scenario.c_str());
    lua_rawset(L, LUA_REGISTRYINDEX);

    // The main loop looks at this.
    lua_pushstring(L, "__osc_launch_requested");
    lua_pushboolean(L, 1);
    lua_rawset(L, LUA_REGISTRYINDEX);

    spdlog::info("LaunchSinglePlayerSession: scenario={}", scenario);
    return 0;
}

} // namespace osc::lua
