#pragma once

#include <array>
#include <cstdint>
#include <string>

struct lua_State;

namespace osc::sim {
class SimState;
class Unit;
class Entity;
}

namespace osc::vfs {
class VirtualFileSystem;
}

namespace osc::lua {

class LuaState;

/// Before the simulation's scripts are loaded.
void register_sim_bindings(LuaState& state, sim::SimState& sim);

/// The body that its blueprint gives it, which is another thing than SetCollisionShape('None').
void revert_unit_collision_shape(lua_State* L, sim::SimState& sim, sim::Unit& unit);

/// For the tests: how many of the tables that scripts passed to Issue* functions were units,
/// and how many were refused.
struct UnitHandleCensus {
    std::uint64_t entries = 0;    ///< values seen in the table
    std::uint64_t handles = 0;    ///< of those, tables carrying a _c_object
    std::uint64_t accepted = 0;   ///< of those, resolved to a live unit
    std::uint64_t unnamed = 0;    ///< a pointer with no usable id field
    std::uint64_t by_scan = 0;    ///< of those, the registry owns the pointer
    std::uint64_t foreign = 0;    ///< of those, it does not — refused
    std::uint64_t mismatched = 0; ///< the id resolves elsewhere, or nowhere
};
UnitHandleCensus unit_handle_census();
void reset_unit_handle_census();

/// Makes a new unit for `to_army` out of this one and destroys the old one, as ChangeUnitArmy
/// does (Moho 0x10315c00). Null when it is refused: a commander, or something that carries one,
/// unless `allow_command`. Leaves nothing on the stack. Never change a unit's army in place:
/// its army has counted it.
sim::Unit* transfer_unit_to_army(lua_State* L, sim::Unit& unit, int to_army,
                                 bool allow_command);

/// Whether the army's unit cap has room for one more of `blueprint`. Units come
/// into the world by this question (Sim::CreateUnit, exe 0x0074fda0), all but
/// what a building is upgraded to (0x005ff4a0). When there is none and `tell`,
/// the brain hears OnUnitCapLimitReached.
bool room_for_unit(lua_State* L, int army, const std::string& blueprint, bool tell);

/// A finished unit that the engine makes itself (a ferry's beacon). Null when there is no such
/// blueprint.
sim::Unit* create_unit(lua_State* L, const char* blueprint, int army, float x, float y, float z);

/// Kills it by its script's Kill, as if it had been shot, and that is the only way for C++ to
/// kill something. False if there is no script, and then nothing has happened, or if the script
/// does not allow it. `instigator` may be null; `damage_type` is OnKilled's third argument.
bool kill_entity_through_lua(lua_State* L, sim::Entity& entity,
                             sim::Entity* instigator = nullptr,
                             const char* damage_type = "Normal");

/// OnTeleportUnit(self, teleporter, location, orientation). A unit that is
/// ordered to teleport is its own teleporter and keeps its heading; retail
/// leaves the location's height 0.
void call_on_teleport_unit(lua_State* L, sim::Unit& unit, float x, float z);

/// Loads /lua/TerrainTypes.lua into 256 places by TypeCode, and returns how many there are (exe
/// 0x0057ea30). Before Projectile.lua and DefaultProjectiles.lua, which ask for a type as soon
/// as they are loaded. `blocking_out` gets the types that nobody can enter (STIMap+0x1434).
int load_terrain_types(LuaState& state, const vfs::VirtualFileSystem& vfs,
                       std::array<bool, 256>* blocking_out = nullptr);

/// The global `categories`, with + - and *. For both states.
void setup_categories_global(lua_State* L);

/// SetIgnoreArmyUnitCap(army, ignore); here for a test.
int l_Sim_SetIgnoreArmyUnitCap(lua_State* L);

/// The seed of a match, before any script runs, as in retail (exe 0x00892a41): from --seed or
/// the host, else by the clock. A run that nobody watches keeps a fixed one, so that tests
/// repeat.
void seed_session(sim::SimState& sim);

} // namespace osc::lua
