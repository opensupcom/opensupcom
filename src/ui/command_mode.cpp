#include "ui/command_mode.hpp"

#include "core/game_profile.hpp"
#include "core/game_state.hpp"
#include "core/profiler.hpp"
#include "ui/build_in_hand.hpp"
#include "ui/console_command.hpp"
#include "ui/console_var.hpp"
#include "ui/lua_call.hpp"
#include "sim/command_names.hpp"
#include "sim/sim_state.hpp"
#include "sim/entity.hpp"
#include "sim/unit.hpp"
#include "sim/weapon.hpp"
#include "lua/lua_handles.hpp"
#include "lua/moho_bindings.hpp"   // push_unit_for_ui
#include "ui/ui_control.hpp"
#include "ui/world_view.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <set>
#include <string>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc::ui {

void prepare_ground_formation(lua_State* L, const sim::SimState& sim,
                               const std::vector<u32>& selection, bool append,
                               i32 focus_army, sim::UnitCommand& command,
                               std::vector<std::string>* choices) {
    using sim::CommandType;
    if (!L || !command.formation_name.empty() ||
        (command.type != CommandType::Attack && command.target_id) ||
        (command.type != CommandType::Attack &&
         command.type != CommandType::Move &&
         command.type != CommandType::AggressiveMove &&
         command.type != CommandType::Patrol)) return;
    Vector3 centre{};
    size_t count = 0;
    bool air = false, surface = false;
    for (u32 id : selection) {
        const auto* e = sim.entity_registry().find(id);
        if (!e || !e->is_unit() || e->destroyed()) continue;
        const auto& unit = static_cast<const sim::Unit&>(*e);
        if (focus_army >= 0 && unit.army() != focus_army) continue;
        if (unit.is_killed() || unit.max_speed() <= 0 || unit.transport_id()) continue;
        Vector3 point = unit.position();
        // With Shift it goes from the last place in the queue (Moho 0x10400420).
        if (append) {
            for (auto it = unit.command_queue().rbegin(); it != unit.command_queue().rend(); ++it) {
                if (it->target_id) {
                    // What is hidden from the player must not show by the shape of the
                    // formation, so the place is that of the army's record.
                    if (const auto* snap = sim.recon_presentation_for(it->target_id, focus_army)) {
                        point = snap->last_known_position;
                        break;
                    }
                    const auto* target = sim.entity_registry().find(it->target_id);
                    if (target && !target->destroyed() &&
                        (focus_army < 0 || !sim.fog_presentation_enabled() ||
                         target->army() == focus_army ||
                         sim.is_ally(focus_army, target->army()) ||
                         sim.has_visual_intel(target, static_cast<u32>(focus_army)))) {
                        point = target->position();
                        break;
                    }
                    continue; // no valid UI target; try the preceding order
                }
                switch (it->type) {
                case CommandType::Move: case CommandType::AggressiveMove:
                case CommandType::Patrol: case CommandType::Attack:
                case CommandType::BuildMobile: case CommandType::Teleport:
                    point = it->target_pos;
                    break;
                default: continue;
                }
                break;
            }
        }
        centre.x += point.x;
        centre.y += point.y;
        centre.z += point.z;
        air |= unit.is_air_unit();
        surface |= !unit.is_air_unit();
        ++count;
    }
    if (count < 2) return;
    const float reciprocal = 1.f / static_cast<float>(count);
    centre.x *= reciprocal; centre.y *= reciprocal; centre.z *= reciprocal;
    const Vector3 delta{command.target_pos.x - centre.x,
                        command.target_pos.y - centre.y,
                        command.target_pos.z - centre.z};
    const float distance = std::sqrt(delta.x * delta.x + delta.y * delta.y + delta.z * delta.z);
    if (!std::isfinite(distance)) return;
    const char* type = !air ? "SurfaceFormations" : surface ? "ComboFormations" : "AirFormations";
    struct StackRestore {
        lua_State* L; int top;
        ~StackRestore() { lua_settop(L, top); }
    } restore{L, lua_gettop(L)};
    lua_getglobal(L, "import");
    if (!lua_isfunction(L, -1)) return;
    lua_pushstring(L, "/lua/formations.lua");
    if (!call_lua(L, 1, 1, "formation import", "/lua/formations.lua") ||
        !lua_istable(L, -1)) return;
    const int module = lua_gettop(L);
    lua_pushstring(L, type);
    lua_gettable(L, module);
    if (!lua_istable(L, -1)) return;
    const int list = lua_gettop(L);
    const int length = luaL_getn(L, list);
    if (length <= 0) return;
    if (choices) {
        choices->clear();
        for (int i = 1; i <= length; ++i) {
            lua_rawgeti(L, list, i);
            if (lua_type(L, -1) == LUA_TSTRING)
                choices->emplace_back(lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    }
    int index = 0;
    lua_pushstring(L, "PickBestFinalFormationIndex");
    lua_gettable(L, module);
    if (lua_isfunction(L, -1)) {
        lua_pushstring(L, type);
        lua_pushnumber(L, distance);
        if (call_lua(L, 2, 1, "PickBestFinalFormationIndex", "/lua/formations.lua")) {
            const double result = lua_tonumber(L, -1);
            if (std::isfinite(result) && result >= 0 && result < std::numeric_limits<int>::max())
                index = static_cast<int>(result);
        }
    }
    // Counted from 0, and one past the end is the first (Moho 0x10163e57).
    lua_rawgeti(L, list, index < length ? index + 1 : 1);
    if (lua_type(L, -1) != LUA_TSTRING) return;
    command.formation_name = lua_tostring(L, -1);
    command.formation_heading = std::atan2(delta.x, delta.z) * (180.f / 3.1415927410125732f);
}

// The functions belong to the module and are not in _G.
static constexpr const char* kCommandModeModule = "/lua/ui/game/commandmode.lua";

CommandMode query_command_mode(lua_State* L) {
    CommandMode cm;
    // GetCommandMode() returns { commandMode, modeData } (commandmode.lua).
    if (!osc::core::push_module_fn(L, kCommandModeModule, "GetCommandMode")) {
        return cm;
    }
    if (!call_lua(L, 0, 1, "GetCommandMode", kCommandModeModule)) return cm;
    if (lua_istable(L, -1)) {
        int t = lua_gettop(L);
        lua_rawgeti(L, t, 1); // commandMode: string, or false when inactive
        if (lua_type(L, -1) == LUA_TSTRING)
            cm.mode = lua_tostring(L, -1);
        lua_pop(L, 1);
        lua_rawgeti(L, t, 2); // modeData: table, or false when inactive
        if (lua_istable(L, -1)) {
            lua_pushstring(L, "name");
            lua_rawget(L, -2);
            if (lua_type(L, -1) == LUA_TSTRING)
                cm.name = lua_tostring(L, -1);
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1); // GetCommandMode result
    return cm;
}

// Where WorldViewParams is, see command_mode.hpp.
static constexpr const char* kWorldViewControlModule =
    "/lua/ui/controls/worldview.lua";

/// __modules[module].WorldViewParams[name], since the name is not in _G.
static f32 world_view_param(lua_State* L, const char* name, f32 fallback) {
    if (!L) return fallback;
    const int top = lua_gettop(L);
    lua_pushstring(L, "__modules");
    lua_rawget(L, LUA_GLOBALSINDEX);
    for (const char* key : {kWorldViewControlModule, "WorldViewParams", name}) {
        if (!lua_istable(L, -1)) break;
        lua_pushstring(L, key);
        lua_rawget(L, -2);
    }
    const f32 value =
        lua_isnumber(L, -1) ? static_cast<f32>(lua_tonumber(L, -1)) : fallback;
    lua_settop(L, top);
    return value;
}

f32 ui_select_tolerance(lua_State* L) {
    // The console variable comes before the table: FAF only ever sets that one, by the player's
    // options. No limit: -1000 means to pick nothing.
    if (console_var_is_set("ui_SelectTolerance")) {
        return console_var_float("ui_SelectTolerance",
                                 UI_SELECT_TOLERANCE_DEFAULT);
    }
    return world_view_param(L, "ui_SelectTolerance", UI_SELECT_TOLERANCE_DEFAULT);
}

void draw_to_deposit(lua_State* L, const sim::SimState& sim, const renderer::Camera& camera,
                     f32 vw, f32 vh, f32& wx, f32& wy, f32& wz) {
    const auto& building = build_in_hand(L).blueprint;
    if (building.empty() || vw <= 0 || vh <= 0) return;
    const bool in_template = lua::build_template_is_active(L);
    if (in_template && !faf_mass_deposit_draws_templates()) return;
    const f32 pixel = pixel_size(camera, vw, vh, wx, wy, wz);
    if (!(pixel > 0)) return;
    const char* const kReach = "ui_ExtractSnapTolerance";
    const f32 own = console_var_float(kReach, 20.0f);
    const f32 wide = console_var_is_set(kReach) ? own : world_view_param(L, kReach, own);
    const f32 pixels = std::max(console_var_float("ui_MinExtractSnapPixels", 20.0f),
                                std::min(console_var_float("ui_MaxExtractSnapPixels", 90.0f),
                                         wide / pixel));
    if (const auto at =
            sim.deposit_for_site(building, wx, wz, pixels * pixel, /*mass_only=*/in_template))
        wx = at->x, wy = at->y, wz = at->z;
}

bool place_under_mouse(lua_State* L, const sim::SimState& sim, const WorldView& view, f32 sx,
                       f32 sy, f32& wx, f32& wy, f32& wz) {
    if (!view.get_mouse_world_pos(sx, sy, wx, wy, wz)) return false;
    draw_to_deposit(L, sim, *view.camera(), static_cast<f32>(view.viewport_width()),
                    static_cast<f32>(view.viewport_height()), wx, wy, wz);
    return true;
}

static bool gets_aboard(const sim::SimState& sim, const std::vector<u32>& selection, const sim::Unit& target,
                        bool fetch) {
    if (target.is_killed() || target.is_being_built() || (!fetch && target.layer() == "Seabed")) return false;
    for (u32 id : selection) {
        const auto* e = sim.entity_registry().find(id);
        if (!e || !e->is_unit() || e->destroyed() || e->is_killed()) continue;
        const auto& selected = static_cast<const sim::Unit&>(*e);
        if (selected.is_being_built()) continue;
        const auto& carrier = fetch ? selected : target;
        const auto& cargo = fetch ? target : selected;
        if (fetch && (carrier.has_category("TELEPORTATION") || cargo.has_category("EXPERIMENTAL") ||
                      carrier.layer() == "Seabed" || !carrier.has_category("TRANSPORTFOCUS")))
            continue;
        const bool beacon = carrier.has_category("FERRYBEACON");
        if (cargo.has_category("COMMAND") && !carrier.has_category("CANTRANSPORTCOMMANDER") && !(beacon && !fetch))
            continue;
        const bool transport = carrier.has_category("TRANSPORTATION") || beacon ||
                               (!fetch && carrier.has_category("TELEPORTATION"));
        if (transport ? !cargo.is_air_unit() : carrier.has_category("AIRSTAGINGPLATFORM") && cargo.is_air_unit())
            return true;
    }
    return false;
}

namespace {

/// The thing under the mouse, as much of it as the army knows.
struct Pointed {
    const sim::SimState& sim;
    const sim::Entity* entity;     ///< null: gone, and only remembered
    const sim::BlipSnapshot* blip; ///< null: one's own, or in sight

    const sim::Unit* unit() const {
        return entity && entity->is_unit() ? static_cast<const sim::Unit*>(entity) : nullptr;
    }
    bool is_unit() const { return blip || entity->is_unit(); }
    bool known() const { return !blip || blip->seen_in_vision(); }
    i32 army() const { return blip ? blip->entity_army : entity->army(); }
    const auto& categories() const { return blip ? blip->categories : entity->categories(); }
    bool is(const char* category) const { return known() && categories().contains(category); }
    bool being_built() const {
        return blip ? known() && blip->fraction_complete < 1 : unit() && unit()->is_being_built();
    }
    bool carried() const { return unit() && unit()->carried(); }
    Vector3 position() const { return entity ? entity->position() : blip->last_known_position; }
    /// Any, once it is gone.
    u8 layer() const { return unit() ? sim::layer_to_bit(unit()->layer()) : 0xFF; }
};

/// Has the unit a weapon for that (exe 0x008c6ad0)? What can move may go nearer. Of a
/// contact nobody has seen yet, only how far away it is counts. Retail also lets what
/// surfaces by itself shoot at aircraft and at the shore; we have no such mode.
bool can_attack(const sim::Unit& unit, const Pointed& target) {
    const u8 mine = sim::layer_to_bit(unit.layer()), theirs = target.layer();
    const u8 land = sim::layer_to_bit("Land"), seabed = sim::layer_to_bit("Seabed"),
             sub = sim::layer_to_bit("Sub");
    if (unit.is_mobile()) {
        if (!target.known()) return true;
        // Other weapons will do once it is in the water, or out of it.
        const auto& motion = unit.motion_type();
        if (mine == land && (theirs == sub || theirs == seabed) &&
            (motion == "RULEUMT_Amphibious" || motion == "RULEUMT_AmphibiousFloating") &&
            unit.has_category("OVERLAYANTINAVY"))
            return true;
        if (mine == seabed && theirs == land && motion == "RULEUMT_Amphibious" &&
            unit.has_category("OVERLAYDIRECTFIRE"))
            return true;
    }
    const auto at = target.position();
    const f32 distance = std::hypot(at.x - unit.position().x, at.z - unit.position().z);
    return std::any_of(unit.weapons().begin(), unit.weapons().end(), [&](const auto& w) {
        if (target.known() &&
            (!(w->fire_target_layer_caps & theirs) ||
             (w->disallowed && w->disallowed->match(target.categories())) ||
             (w->only_allowed && !w->only_allowed->match(target.categories()))))
            return false;
        return unit.is_mobile() || (distance >= w->min_range && distance <= w->max_range);
    });
}

} // namespace

// Exe 0x008247a0. Left out: a right click on the mark of an attack order joins that
// attack, and the branch for `switch_right_click_behavior`, an option neither game's
// scripts have.
RightMouseOrder right_mouse_order(const sim::SimState& sim, i32 army,
                                  const std::vector<u32>& selection, u32 on) {
    const auto& registry = sim.entity_registry();
    std::vector<const sim::Unit*> units;
    for (u32 id : selection)
        if (const auto* e = registry.find(id); e && e->is_unit() && !e->destroyed() && !e->is_killed())
            units.push_back(static_cast<const sim::Unit*>(e));
    if (army < 0 || units.empty()) return {};
    const auto can = [&](const char* cap) {
        return std::any_of(units.begin(), units.end(), [&](const auto* u) { return u->has_command_cap(cap); });
    };
    const RightMouseOrder move{can("RULEUCC_Move") ? "RULEUCC_Move" : "", 0};

    const auto* entity = on ? registry.find(on) : nullptr;
    if (entity && entity->destroyed()) entity = nullptr;
    const Pointed target{sim, entity, on ? sim.recon_presentation_for(on, army) : nullptr};
    if (!entity && !target.blip) return move;
    const i32 owner = target.army();
    // Shots and shields belong to an army too, but no order goes to one.
    if (!target.is_unit() && !entity->is_prop()) return move;
    const bool enemy = owner >= 0 && sim.is_enemy(army, owner);
    const bool ally = owner >= 0 && (owner == army || sim.is_ally(army, owner));

    const bool attack = can("RULEUCC_Attack");
    if (enemy && attack &&
        std::any_of(units.begin(), units.end(), [&](const auto* u) { return can_attack(*u, target); }))
        return {"RULEUCC_Attack", on};

    if (!ally && target.is_unit() && target.known() && !target.being_built() && !target.carried() &&
        (!target.unit() || target.unit()->capturable()) && can("RULEUCC_Capture"))
        return {"RULEUCC_Capture", on};

    if ((enemy || owner < 0 || target.is("RECLAIMFRIENDLY")) &&
        (target.is("RECLAIMABLE") || target.being_built()) && !target.carried() && can("RULEUCC_Reclaim"))
        return {"RULEUCC_Reclaim", on};

    if (const auto* own = owner == army ? target.unit() : nullptr) {
        if (can("RULEUCC_CallTransport") && gets_aboard(sim, selection, *own, false))
            return {"RULEUCC_CallTransport", on};
        if (own->has_command_cap("RULEUCC_CallTransport") && gets_aboard(sim, selection, *own, true))
            return {"RULEUCC_Transport", on};
        // Factories alone send what they build to a ferry (0x008235c0).
        if (own->has_category("FERRYBEACON") &&
            std::all_of(units.begin(), units.end(), [](const auto* u) { return u->has_category("FACTORY"); }))
            return {"RULEUCC_CallTransport", on};
    }

    if (enemy) return attack ? RightMouseOrder{"RULEUCC_Invalid", on} : move;

    const auto* friendly = target.unit();
    if (!friendly) return move;
    const bool repair = can("RULEUCC_Repair");
    // A factory or a silo that is being built is guarded, to help it afterwards too.
    if (repair && target.being_built() &&
        (friendly->is_mobile() || !(target.is("FACTORY") || target.is("SILO"))))
        return {"RULEUCC_Repair", on};
    if (can("RULEUCC_Guard") && !target.is("CAMPAIGNGATE") &&
        std::any_of(units.begin(), units.end(), [&](const auto* u) { return u != friendly; }))
        return {"RULEUCC_Guard", on};
    if (repair && ((ally && friendly->health() < friendly->max_health()) ||
                   friendly->has_unit_state("Upgrading")))
        return {"RULEUCC_Repair", on};
    return move;
}

RightMouseOrder resolve_right_mouse_order(const sim::SimState& sim,
                                          const WorldView& wv, i32 army,
                                          const std::vector<u32>& selection,
                                          f32 mx, f32 my, f32 tolerance_px) {
    if (selection.empty()) return {};
    const auto found = pick_command_targets(
        wv, sim, army, mx, my, tolerance_px,
        want_bit(TargetWant::Enemy) | want_bit(TargetWant::Friendly) | want_bit(TargetWant::Reclaimable));
    return right_mouse_order(sim, army, selection,
                             found.enemy ? found.enemy : found.friendly ? found.friendly : found.reclaimable);
}

void end_command_mode(lua_State* L, bool is_cancel) {
    if (!osc::core::push_module_fn(L, kCommandModeModule, "EndCommandMode")) {
        return;
    }
    lua_pushboolean(L, is_cancel ? 1 : 0);
    call_lua(L, 1, 0, "EndCommandMode", kCommandModeModule);
}

static bool same_word(const std::string& a, const std::string& b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(),
                      [](unsigned char x, unsigned char y) {
                          return std::tolower(x) == std::tolower(y);
                      });
}

bool start_command_mode(lua_State* L, const std::string& mode,
                        const std::string& name) {
    if (!osc::core::push_module_fn(L, kCommandModeModule, "StartCommandMode"))
        return false;
    const int fn = lua_gettop(L);

    const CommandMode current = query_command_mode(L);
    if (same_word(current.mode, mode) && same_word(current.name, name)) {
        lua_settop(L, fn - 1);
        end_command_mode(L, false);
        return true;
    }

    bool capable = false;
    osc::lua::push_selected_units_for_ui(L);
    const int n = luaL_getn(L, -1);
    for (int i = 1; i <= n && !capable; ++i) {
        lua_rawgeti(L, -1, i);
        const auto* u = osc::lua::check_unit(L, -1);
        capable = u && !u->destroyed() && u->has_command_cap(name);
        lua_pop(L, 1);
    }
    lua_settop(L, fn);
    if (!capable) {
        lua_pop(L, 1);
        return true;
    }

    lua_pushstring(L, mode.c_str());
    lua_newtable(L);
    lua_pushstring(L, "name");
    lua_pushstring(L, name.c_str());
    lua_rawset(L, -3);
    call_lua(L, 2, 0, "StartCommandMode", name.c_str());
    return true;
}

void select_by_category(lua_State* L, const SelectByCategoryWords& words) {
    osc::lua::CategorySelection args;
    args.expression = words.expression;
    args.add = words.add;
    args.in_view = words.in_view;
    args.nearest = words.nearest;
    args.idle = words.idle;
    args.go_to = words.go_to;
    args.exclude_engineers = words.exclude_engineers;
    osc::lua::select_units_by_category(L, args);
}

void expand_selection(lua_State* L) { osc::lua::select_all_of_selected_kinds(L); }

void track_units(lua_State* L, const std::string& camera) { osc::lua::track_selected_units(L, camera); }

bool issue_command(lua_State* L, const std::string& word) {
    return osc::lua::console_issue_command(L, word);
}

bool adjacency_helps(lua_State* L, u32 unit, const std::string& blueprint) {
    lua_pushstring(L, "osc_sim_state");
    lua_rawget(L, LUA_REGISTRYINDEX);
    const auto* sim = static_cast<const sim::SimState*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    auto* neighbour = sim ? sim->entity_registry().find(unit) : nullptr;
    if (!neighbour) return false;
    constexpr const char* NAME = "OnDetectAdjacencyBonus";
    const int top = lua_gettop(L);
    bool yes = false;
    if (core::push_module_fn(L, core::kGameMainModule, NAME)) {
        lua::push_unit_for_ui(L, neighbour);
        lua_pushstring(L, "__blueprints");
        lua_rawget(L, LUA_GLOBALSINDEX);
        if (lua_istable(L, -1)) {
            lua_pushstring(L, blueprint.c_str());
            lua_gettable(L, -2);
            lua_remove(L, -2);
        }
        yes = call_lua(L, 2, 1, NAME, core::kGameMainModule) && lua_toboolean(L, -1);
    }
    lua_settop(L, top);
    return yes;
}

BuildFootprint build_footprint(lua_State* L, const std::string& blueprint_id) {
    BuildFootprint foot;
    const int top = lua_gettop(L);
    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    for (const char* key : {blueprint_id.c_str(), "Footprint"}) {
        if (!lua_istable(L, -1)) break;
        lua_pushstring(L, key);
        lua_rawget(L, -2);
    }
    if (lua_istable(L, -1)) {
        const auto side = [&](const char* key, f32& size) {
            lua_pushstring(L, key);
            lua_rawget(L, -2);
            if (lua_isnumber(L, -1)) size = static_cast<f32>(lua_tonumber(L, -1));
            lua_pop(L, 1);
        };
        side("SizeX", foot.x);
        side("SizeZ", foot.z);
    }
    lua_settop(L, top);
    return foot;
}

void sync_build_ghost(lua_State* L) {
    CommandMode cm = query_command_mode(L);
    BuildInHand& in_hand = build_in_hand(L);

    // For the log, once: shows whether a click on a build icon has reached the mode.
    if (cm.is_build() && !cm.name.empty()) {
        static bool seen = false;
        if (!seen) {
            seen = true;
            spdlog::info("command mode ACTIVE: build '{}' — the build-icon "
                         "click reached StartCommandMode", cm.name);
        }
    }

    if (!cm.is_build() || cm.name.empty()) {
        // Nothing to place any more.
        in_hand.blueprint.clear();
        // Every frame, so that a drag ends also when nobody saw the button come up.
        in_hand.press.reset();
        return;
    }

    std::string bp = cm.name;
    std::transform(bp.begin(), bp.end(), bp.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    // Nothing to do: the renderer follows the mouse by itself.
    const bool in_reach = cm.mode == "buildanchored";
    if (in_hand.blueprint == bp && in_hand.in_reach == in_reach) return;

    const auto foot = build_footprint(L, bp);
    in_hand.blueprint = bp;
    in_hand.foot_x = foot.x;
    in_hand.foot_z = foot.z;
    in_hand.in_reach = in_reach;
}

/// A position with number and name keys.
static void push_position(lua_State* L, f32 x, f32 y, f32 z) {
    lua_newtable(L);
    int t = lua_gettop(L);
    const f32 v[3] = {x, y, z};
    const char* names[3] = {"x", "y", "z"};
    for (int i = 0; i < 3; ++i) {
        lua_pushnumber(L, i + 1);
        lua_pushnumber(L, v[i]);
        lua_rawset(L, t);
        lua_pushstring(L, names[i]);
        lua_pushnumber(L, v[i]);
        lua_rawset(L, t);
    }
}

std::string command_type_name(sim::CommandType type) {
    for (const auto& c : sim::kCommandNames)
        if (c.type == type) return c.command;
    return "";
}

/// Push the table both scripts below are given; see IssuedCommand.
static void push_command_table(lua_State* L, const IssuedCommand& cmd,
                               sim::SimState* sim) {
    lua_newtable(L);
    const int table = lua_gettop(L);
    const auto set_top = [&](const char* key, int into) {
        lua_pushstring(L, key);
        lua_insert(L, -2);
        lua_rawset(L, into);
    };

    lua_newtable(L);
    int n = 0;
    for (u32 id : cmd.unit_ids) {
        auto* e = sim ? sim->entity_registry().find(id) : nullptr;
        if (!e || e->destroyed()) continue;
        osc::lua::push_unit_for_ui(L, e);
        lua_rawseti(L, -2, ++n);
    }
    set_top("Units", table);

    lua_pushstring(L, cmd.blueprint.c_str());
    set_top("Blueprint", table);

    lua_newtable(L);
    const int target = lua_gettop(L);
    lua_pushstring(L, !cmd.has_target            ? "None"
                      : cmd.target_entity_id != 0 ? "Entity"
                                                  : "Position");
    set_top("Type", target);
    if (cmd.has_target) {
        if (cmd.target_entity_id != 0) {
            osc::lua::push_entity_id(L, cmd.target_entity_id);
            set_top("EntityId", target);
        }
        push_position(L, cmd.x, cmd.y, cmd.z);
        set_top("Position", target);
    }
    set_top("Target", table);

    if (!cmd.lua_params.is_nil()) {
        osc::lua::push_lua_value(L, cmd.lua_params);
        set_top("LuaParams", table);
    }
    lua_pushstring(L, cmd.type.c_str());
    set_top("CommandType", table);
    lua_pushboolean(L, cmd.clear);
    set_top("Clear", table);
}

void notify_command_issued(lua_State* L, const IssuedCommand& cmd,
                           sim::SimState* sim) {
    if (!osc::core::push_module_fn(L, kCommandModeModule, "OnCommandIssued"))
        return;
    push_command_table(L, cmd, sim);
    call_lua(L, 1, 0, "OnCommandIssued", cmd.type.c_str());
}

bool verify_script_command(lua_State* L, IssuedCommand& cmd,
                           sim::SimState* sim) {
    static constexpr const char* kModule = "/lua/user/UserScriptCommand.lua";
    const int top = lua_gettop(L);
    lua_pushstring(L, "import");
    lua_rawget(L, LUA_GLOBALSINDEX);
    lua_pushstring(L, kModule);
    if (!call_lua(L, 1, 1, "import", kModule) || !lua_istable(L, -1)) {
        lua_settop(L, top);
        return false;
    }
    lua_pushstring(L, "VerifyScriptCommand");
    lua_gettable(L, -2);
    push_command_table(L, cmd, sim);
    if (!call_lua(L, 1, 1, "VerifyScriptCommand", kModule) ||
        !lua_istable(L, -1)) {
        lua_settop(L, top);
        return false;
    }
    const int answer = lua_gettop(L);
    lua_pushstring(L, "UserValidated");
    lua_rawget(L, answer);
    const bool valid = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    if (valid) {
        cmd.unit_ids.clear();
        lua_pushstring(L, "AuthorizedUnits");
        lua_rawget(L, answer);
        if (lua_istable(L, -1))
            for (int i = 1, count = luaL_getn(L, -1); i <= count; ++i) {
                lua_rawgeti(L, -1, i);
                if (const auto* u = osc::lua::check_unit(L, -1))
                    cmd.unit_ids.push_back(u->entity_id());
                lua_pop(L, 1);
            }
        lua_pop(L, 1);
        lua_pushstring(L, "AuthorizedUnits");
        lua_pushnil(L);
        lua_rawset(L, answer);
        if (auto params = osc::lua::read_lua_value(L, answer))
            cmd.lua_params = std::move(*params);
    }
    lua_settop(L, top);
    return valid && !cmd.unit_ids.empty();
}

void update_world_view_cursors(lua_State* L, UIControlRegistry& registry) {
    if (!L) return;
    PROFILE_ZONE("UI::pointer");
    for (const auto& p : registry.all()) {
        auto* wv = dynamic_cast<WorldView*>(p.get());
        if (!wv || wv->destroyed() || wv->hidden()) continue;
        if (wv->lua_table_ref() < 0) continue;
        // Only the view the mouse is in (EXE 0x876d2f). The other one has no
        // order under the mouse, and would put the plain arrow back.
        if (const auto* under = registry.world_cursor().view;
            under && under != wv)
            continue;
        lua_rawgeti(L, LUA_REGISTRYINDEX, wv->lua_table_ref());
        lua_pushstring(L, "OnUpdateCursor");
        lua_gettable(L, -2); // through the class metatable, not rawget
        if (!lua_isfunction(L, -1)) {
            lua_pop(L, 2);
            continue;
        }
        lua_pushvalue(L, -2); // self
        call_lua(L, 1, 0, "OnUpdateCursor", "/lua/ui/controls/worldview.lua");
        lua_pop(L, 1); // the WorldView table
    }
}

bool order_name_to_command(const std::string& name, sim::CommandType& out) {
    if (const auto* c = sim::find_command_by_cap(name)) {
        out = c->type;
        return true;
    }
    static std::set<std::string> said;
    if (said.insert(name).second) {
        const auto* refused = sim::find_refused_order(name);
        spdlog::warn("Order '{}' does nothing on a world click: {}", name,
                     refused ? refused->reason : "not an order retail knows");
    }
    return false;
}

} // namespace osc::ui
