#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>

#include "core/quaternion.hpp"
#include "core/types.hpp"

struct lua_State;

namespace osc::vfs { class VirtualFileSystem; }

namespace osc::sim {
class SimState;
class Entity;
class Unit;
}

namespace osc::ui {
class UIControlRegistry;
}

namespace osc::lua {

class LuaState;
struct SessionConfig;

/// Fills the global table `moho`. Before globalInit.lua runs.
void register_moho_bindings(LuaState& state, sim::SimState& sim);
/// The same for a state whose sim is not there yet: what needs one answers so.
void register_moho_bindings(LuaState& state);

/// The interface's functions, and the registry of controls. After register_moho_bindings.
void register_ui_bindings(LuaState& state, ui::UIControlRegistry& registry);

/// GetEconomyTotals, GetSimTicksPerSecond and FlushEvents, for the interface.
void register_economy_bindings(LuaState& state);

/// Whether OpenURL gives `url` to the browser: http or https, a host, and no
/// blank, quote, backslash or control character.
bool is_web_address(std::string_view url);
/// What OpenURL calls with an address it accepts. A test puts its own here, so
/// that no browser opens; the one before comes back.
using BrowserOpener = void (*)(const char* url);
BrowserOpener set_browser_opener(BrowserOpener opener);

/// `text` in the game's own dialog, with OK, over whatever is on the screen.
void show_notice(lua_State* ui_L, const std::string& text);

/// Puts a file or a folder into the trash; false when that did not happen, and it is still there.
using Trash = bool (*)(const std::filesystem::path& folder);
/// What RemoveProfileDirectories and RemoveSpecialFile do it with. There is none until the program
/// has set one: then the folders stay, and a file is deleted. The one before comes back.
Trash set_trash(Trash trash);

/// What LaunchReplaySession does with a file: gives it to whoever starts matches. Answers "", or a
/// sentence for the player why it cannot be played. Without one no replay is played.
using ReplayOpener = std::function<std::string(const std::string& file)>;
void set_replay_opener(ReplayOpener open);

/// Our own folder: savegames and replays are in it, and it is LOCAL_APPDATA to the scripts. What a
/// test or the program has set for this state, else beside the settings, else the usual place of
/// the system.
std::filesystem::path user_data_root(lua_State* L);

/// Where the last match is written down, for the profile that is in use: in its folder for
/// replays, as in the original. Empty when the profile's name is no name of a folder.
std::filesystem::path last_replay_file(lua_State* ui_L);
/// Saves the match on the screen under a name of the player's. "" or what the player reads if that fails.
std::string save_current_replay(lua_State* ui_L, const std::string& profile, const std::string& name);

/// At a new match or when one ends: what scripts have added must not get into the next one.
void reset_ui_scenario_info(lua_State* L, bool forget_sim = false);
void prepare_ui_scenario_info(lua_State* L, vfs::VirtualFileSystem& vfs,
                              const SessionConfig& config);

/// Gives GetFrame(0) its class of /lua/maui/frame.lua, which does not exist yet when the frame
/// is made. After globalInit.lua, and again when a match's modules are dropped. The class's
/// constructor is not run, because it would undo the size of the window.
void bind_root_frame_class(LuaState& state);

/// The name of the player here: that of the army being watched, else of the first human one. Whoever
/// watches a replay is none of its players.
std::string local_client_name(lua_State* L);

/// LanHost, LanJoin and LanNetStatus. register_ui_bindings calls it.
void register_lan_ui_bindings(LuaState& state);

/// What FAF's program has and the original has not (faf_extensions.cpp). Does no harm in
/// vanilla.
void register_faf_extensions(LuaState& state);

/// Simple answers for functions that the interface's scripts expect. Nothing that is registered
/// already is replaced.
void register_front_end_fallback_bindings(LuaState& state);

/// Runs __init and __post_init of the class on an object that the engine has made. `tbl` is
/// absolute, and the metatable has to be set. An error is logged and not raised.
void call_class_initialisers(lua_State* L, int tbl);

/// Makes a prop with its table and calls OnCreate, where Prop.lua works out what it is worth.
/// Pushes the table, or nil, and returns the entity id, or 0.
u32 create_prop(lua_State* L, sim::SimState& sim, const char* blueprint_path,
                f32 x, f32 y, f32 z, const Quaternion& orientation,
                f32 scale_x = 1.0f, f32 scale_y = 1.0f, f32 scale_z = 1.0f);

void set_instance_metatable(lua_State* L, int tbl, const char* moho_methods,
                            const char* script_class_key);

/// Gives the table at `tbl` (absolute) the projectile's own script class. False if there is
/// none; use set_instance_metatable with "projectile_methods" then.
bool attach_projectile_script_class(lua_State* L, int tbl,
                                    const std::string& bp_path);

/// For the log: where projectiles got their class from.
struct ProjScriptCensus {
    osc::u64 attached = 0;
    osc::u64 no_blueprint = 0;     ///< created with no blueprint id at all
    osc::u64 not_proj_bp = 0;      ///< blueprint path is not *_proj.bp
    osc::u64 no_script_file = 0;   ///< no *_script.lua beside the blueprint
    osc::u64 import_failed = 0;
    osc::u64 no_typeclass = 0;
    /// Without a script of their own, but with the base class of /lua/sim/Projectile.lua.
    osc::u64 base_class_fallback = 0;
};
ProjScriptCensus projectile_script_census();

/// For the log: where units got their class from. `fallback` is the base class, so nothing of
/// the unit's own script runs. The `*_bps` sets name the blueprints.
struct UnitScriptCensus {
    osc::u64 no_script_file = 0;  ///< no /units/<id>/<id>_script.lua at all
    osc::u64 import_failed = 0;   ///< script exists but import() failed
    osc::u64 typeclass = 0;       ///< resolved via module.TypeClass (retail contract)
    osc::u64 by_name = 0;         ///< resolved via module[upper(bp_id)] (legacy)
    osc::u64 fallback = 0;        ///< neither -> base unit class
    std::set<std::string> typeclass_bps;
    std::set<std::string> by_name_bps;
    std::set<std::string> fallback_bps;
    std::set<std::string> no_script_bps;
    std::set<std::string> import_failed_bps;
};
UnitScriptCensus unit_script_census();

/// For the log: engineers' platoons that gave up at once, and why.
const std::map<std::string, osc::u64>& disband_fast_census();

/// For the log: what Unit:CanPathTo answered.
struct CanPathCensus {
    osc::u64 yes = 0;
    osc::u64 no = 0;
    osc::u64 no_on_obstacle = 0;  ///< ...standing inside a footprint
};
CanPathCensus& canpath_census();

/// For the log: how long GetCurrentUnits takes, with OSC_GCU_SHADOW=1 beside a scan over all
/// units.
struct GetCurrentUnitsStats {
    osc::u64 calls = 0;         ///< category-filtered calls (the hot form)
    osc::u64 map_ns = 0;        ///< time in the Units_Active sum
    osc::u64 shadow_calls = 0;  ///< calls that also ran the scan
    osc::u64 scan_ns = 0;       ///< time in the registry scan
    osc::u64 mismatches = 0;    ///< calls where the two answers differed
    osc::i64 mismatch_sum = 0;  ///< signed sum of (map - scan) over those
};
GetCurrentUnitsStats& get_current_units_stats();

/// After the projectile's table reference has been stored.
void run_projectile_class_init(lua_State* L, int tbl,
                              const std::string& bp_path);

/// Pushes a new table {_c_object = ptr} with its metatable. `generation`, from 0 on, says which
/// match it is from.
void push_instance(lua_State* L, const char* moho_methods,
                   const char* script_class_key, void* ptr,
                   double generation = -1.0);

/// Makes the table of each weapon and calls its OnCreate, by the class that the unit's script
/// names. After the unit's own OnCreate has returned. An error in one is logged, and the others
/// go on.
void create_unit_weapon_objects(lua_State* L, sim::Unit* unit);

/// Ends an entity that lives on as another one, because its army has changed. Everything of an
/// ordinary end, but nobody hears of a death.
void retire_entity_for_transfer(lua_State* L, sim::Entity& e);

/// The end of an entity that was destroyed: its neighbours and scripts hear of it
/// while its handle still answers, then the handle goes, and it with it.
void finalize_destruction(lua_State* L, sim::SimState& owner, sim::Entity& e);

/// Push the interface's table for a unit: one per unit for as long as it lives
/// (ui_user_unit.cpp). Pushes exactly 1 value.
void push_unit_for_ui(lua_State* L, sim::Entity* entity);

/// The template of buildings to be placed (SetActiveBuildTemplate): how much room it takes,
/// and each building's place from the first one's. Without one, no buildings.
struct BuildTemplate {
    struct Building {
        std::string blueprint;
        f32 x = 0, z = 0;
    };
    f32 width = 0, depth = 0;
    std::vector<Building> buildings;
};
BuildTemplate active_build_template(lua_State* L);
bool build_template_is_active(lua_State* L);

/// Let go of the tables of units that are gone. Once per sim beat.
void release_dead_user_units(lua_State* L);

/// Push the current selection as a Lua array table onto the UI Lua state stack.
/// Pushes exactly 1 value.
void push_selected_units_for_ui(lua_State* L);

/// What the player has picked out of a transport's cargo in the panel
/// (AddToSessionExtraSelectList), by id.
std::vector<u32> extra_selected_units(lua_State* L);

/// The arguments of retail's ONE select-by-category routine (exe 0x0086be90).
/// Its two callers are the UI global `UISelectionByCategory` (0x0086c990,
/// which passes false for the last two) and the console command
/// `UI_SelectByCategory`, whose `+modifier` words are these flags.
struct CategorySelection {
    std::string expression;          ///< "A B" intersects, "A, B" unites
    bool add = false;                ///< +add: keep the current selection
    bool in_view = false;            ///< +inview
    bool nearest = false;            ///< +nearest: to the cursor's world point
    bool idle = false;               ///< +idle
    bool go_to = false;              ///< +goto: aim the camera at the result
    bool exclude_engineers = false;  ///< +excludeengineers: ENGINEER, COMMAND
};
void select_units_by_category(lua_State* L, const CategorySelection& args);

/// `UI_ExpandCurrentSelection`, Ctrl-Z: all of the player's units, wherever they are, of
/// a kind that is selected.
void select_all_of_selected_kinds(lua_State* L);

/// `UI_TrackUnit <camera>`, T: that camera follows the units selected. It lets go when it
/// follows the first of them already, or when nothing is selected.
void track_selected_units(lua_State* L, const std::string& camera);

/// The console's `IssueCommand Stop`, vanilla's S: an order for the selected units,
/// by the way the UI global of that name takes, so the sim gets it at a tick. False:
/// a word nobody knows.
bool console_issue_command(lua_State* L, std::string word);

} // namespace osc::lua
