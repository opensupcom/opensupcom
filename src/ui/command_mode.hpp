#pragma once

#include "sim/unit_command.hpp"

#include "lua/lua_value.hpp"

#include <string>
#include <vector>

struct lua_State;

namespace osc::sim {
class SimState;
class Unit;
}

namespace osc::ui {

class UIControlRegistry;
class WorldView;

// What the next click on the world does, as the scripts have set it (commandmode.lua): "build"
// and "buildanchored" place a building, "order" gives a RULEUCC_* order, "ping" is the scripts'
// own. Read from GetCommandMode() whenever it is needed; inactive without a game interface.
struct CommandMode {
    std::string mode;   // "", "build", "buildanchored", "order", "ping"
    std::string name;   // blueprint id (build) or RULEUCC_* order name (order)

    bool active() const { return !mode.empty(); }
    bool is_build() const { return mode == "build" || mode == "buildanchored"; }
    bool is_order() const { return mode == "order"; }
    bool is_ping() const { return mode == "ping"; }
};

CommandMode query_command_mode(lua_State* L);

// The formation of a right click on the ground with several units, by the scripts' own list.
// The click asks for it; IssueMove of a script does not.
void prepare_ground_formation(lua_State* L, const sim::SimState& sim,
                               const std::vector<u32>& selection, bool append,
                               i32 focus_army, sim::UnitCommand& command,
                               std::vector<std::string>* choices = nullptr);

// WorldViewParams.ui_SelectTolerance of /lua/ui/controls/worldview.lua: by how many pixels
// something may be missed (exe 0x00875273). UI_SELECT_TOLERANCE_DEFAULT when it is not there.
f32 ui_select_tolerance(lua_State* L);

// What a right click on a thing is for the selected units, `on` nothing with 0. The
// first of these that holds, whoever of them is meant by it:
//   Attack         an enemy one of them has a weapon for
//   Capture        no ally's, a finished unit that can be captured
//   Reclaim        an enemy's, nobody's or RECLAIMFRIENDLY, and RECLAIMABLE or unfinished
//   CallTransport  one's own that one of them can board, or factories alone on a ferry
//   Transport      one's own that one of them can fetch
//   Invalid        any other enemy, for those who can attack: the cursor says no
//   Repair         unfinished, but for a factory and a silo
//   Guard          any other unit but the selected one itself
//   Repair         one that cannot be guarded, damaged or upgrading
//   Move           everything else
// Each asks whether one of them has the order at all (exe 0x008247a0). The name is
// empty when there is nothing to be told, and 0 the target of a Move.
struct RightMouseOrder {
    std::string name;
    u32 target_id = 0;
};
RightMouseOrder right_mouse_order(const sim::SimState& sim, i32 army,
                                  const std::vector<u32>& selection, u32 on);

// The same for the place (mx, my) in the view. The click and the order cursor
// (moho.UIWorldView:GetRightMouseButtonOrder) both ask this.
RightMouseOrder resolve_right_mouse_order(const sim::SimState& sim,
                                          const WorldView& wv, i32 army,
                                          const std::vector<u32>& selection,
                                          f32 mx, f32 my, f32 tolerance_px);

// Calls EndCommandMode(isCancel). Only while a mode is active.
void end_command_mode(lua_State* L, bool is_cancel);

// The console command `StartCommandMode <mode> <RULEUCC_*>` (exe 0x00839440). The same mode a
// second time ends it; a mode for which no selected unit has the cap does nothing. False only
// without the scripts' module.
bool start_command_mode(lua_State* L, const std::string& mode,
                        const std::string& name);

// The console command `UI_SelectByCategory`.
struct SelectByCategoryWords;
void select_by_category(lua_State* L, const SelectByCategoryWords& words);

// The console's `UI_ExpandCurrentSelection` and `UI_TrackUnit <camera>`.
void expand_selection(lua_State* L);
void track_units(lua_State* L, const std::string& camera);

// The console's `IssueCommand <word>`; false for a word nobody knows.
bool issue_command(lua_State* L, const std::string& word);

// Shows the building of the mode under the mouse, or takes it away. Once a frame. `L` is the
// interface's state.
void sync_build_ghost(lua_State* L, sim::SimState& sim);

// Would something of this blueprint beside the unit help one of them? What gamemain.lua's
// OnDetectAdjacencyBonus(unit, blueprint) says, and that is yes as shipped (exe 0x00844a10).
bool adjacency_helps(lua_State* L, const sim::Unit& unit, const std::string& blueprint);

// Footprint.SizeX and SizeZ of a blueprint, by which its site is snapped: 1 without one.
struct BuildFootprint {
    f32 x = 1, z = 1;
};
BuildFootprint build_footprint(lua_State* L, const std::string& blueprint_id);

// Calls OnUpdateCursor of every world view, once a frame. The scripts choose the picture.
void update_world_view_cursors(lua_State* L, UIControlRegistry& registry);

// The command that a RULEUCC_* name asks for. False for a cap that is no order here; the log
// says why, once for each name.
bool order_name_to_command(const std::string& name, sim::CommandType& out);

// An order the player has just given, as the engine tells the scripts of it: commandmode.lua's
// OnCommandIssued(command), and before a script order UserScriptCommand.lua's
// VerifyScriptCommand(command). The table has these fields and no others (exe 0x00843ca0):
//   Units        every unit it was given to, always a table
//   Blueprint    what is to be built, "" when nothing is
//   Target       {Type, EntityId, Position}; Type is Entity, Position or None
//   LuaParams    a script order's parameters, only when it has some
//   CommandType  EUnitCommandType without its prefix
//   Clear        did it replace the units' orders: false with Shift held
struct IssuedCommand {
    std::string type;       // 'Move', 'Attack', 'BuildMobile', ... — the keys of
                            // Only for BuildMobile.
    std::string blueprint;  // BuildMobile only: what is being placed
    f32 x = 0, y = 0, z = 0; // where the order was given

    /// Becomes `Units`.
    std::vector<u32> unit_ids;

    /// Becomes `Target.EntityId`; 0 for the ground.
    u32 target_entity_id = 0;

    bool has_target = true;

    bool clear = true;

    lua::LuaValue lua_params;
};

/// RULEUCC_Script: ask /lua/user/UserScriptCommand.lua whether `cmd` may be
/// given. If so its answer becomes the order's parameters and names the units
/// that get it; the others are dropped from `cmd.unit_ids` (exe 0x008276f4).
bool verify_script_command(lua_State* L, IssuedCommand& cmd, sim::SimState* sim);

// Tells the scripts of an order (OnCommandIssued of commandmode.lua). They end the mode after
// it and draw the marks on the ground.
void notify_command_issued(lua_State* L, const IssuedCommand& cmd,
                           sim::SimState* sim);

std::string command_type_name(sim::CommandType type);

} // namespace osc::ui
