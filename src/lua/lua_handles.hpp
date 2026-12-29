#pragma once
/// From a Lua table to the engine object it stands for. Scripts keep tables longer than the
/// objects live, so the address in the table (`_c_object`) is only compared with what there is
/// now and never followed before that. `_c_sim_gen` says which match the table is from, and the
/// entity id, the owner's id or the army where to look.
/// All of these return null for a table whose object is gone, from another match, or malformed.
/// `idx` may be negative.

struct lua_State;

namespace osc::sim {
class ArmyBrain;
class Entity;
class Manipulator;
class Navigator;
class Platoon;
class Projectile;
class Unit;
class Weapon;
} // namespace osc::sim

namespace osc::lua {

/// Any entity that is still registered. It may be destroyed() until the tick ends.
sim::Entity* check_entity(lua_State* L, int idx = 1);
sim::Unit* check_unit(lua_State* L, int idx = 1);

/// Can the unit build this blueprint, by its own, less what is taken from its army and
/// from itself?
bool unit_can_build(lua_State* L, const sim::Unit& unit, const char* bp_id);
sim::Projectile* check_projectile(lua_State* L, int idx = 1);

/// The unit that owns a weapon, navigator or manipulator table. Retail's weapon
/// scripts reach the unit constantly (self.unit), so several weapon_* bindings
/// take the unit, not the weapon.
sim::Unit* check_owner_unit(lua_State* L, int idx = 1);
sim::Weapon* check_weapon(lua_State* L, int idx = 1);
sim::Navigator* check_navigator(lua_State* L, int idx = 1);
/// Null for one that is finished, even before its unit erases it.
sim::Manipulator* check_manipulator(lua_State* L, int idx = 1);

sim::ArmyBrain* check_brain(lua_State* L, int idx = 1);
/// Null for a platoon that has been disbanded, even before it is freed.
sim::Platoon* check_platoon(lua_State* L, int idx = 1);

/// The entity id a table claims, or 0. The handle is NOT checked.
unsigned handle_entity_id(lua_State* L, int idx = 1);

/// Push an entity id as scripts see it: a STRING, "%d", in both states (EXE
/// 0x006927b0, 0x008c8350, and 0x00848051, 0x00843e85 for the tables that carry
/// one). They use it as a table key and compare it with tostring(id).
void push_entity_id(lua_State* L, unsigned id);

/// Note on the table at `idx` whose handle it is: `_entity_id`, a number, for
/// handle_entity_id. Scripts keep a field EntityId of their own.
void set_handle_entity_id(lua_State* L, int idx, unsigned id);

} // namespace osc::lua
