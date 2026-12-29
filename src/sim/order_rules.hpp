#pragma once

#include "sim/unit_command.hpp"

#include <vector>

namespace osc::sim {

class SimState;
class Unit;

/// Does retail let this unit have this order? Asked once, when it is given
/// (UNIT_IssueCommand's test, exe 0x006f6460, Moho 0x102ca420). A unit that is
/// refused keeps the orders it has, also when the new one was to replace them:
/// a factory in the middle of a selection does not lose its production to a Move.
///
/// Boarding a transport (exe 0x006f7673, Moho 0x102cb628) is not asked about here.
bool accepts_order(const SimState& sim, const Unit& unit, const UnitCommand& order,
                   bool clear_existing);

/// The same units were told the same thing last and are doing nothing else after
/// it: the order says nothing new (exe 0x006f662d, Moho 0x102ca5c4..0x102ca868).
bool repeats_order(const SimState& sim, const std::vector<u32>& unit_ids,
                   const UnitCommand& order);

/// Points an order at a blip to where that leads now: to the unit while that lives, seen
/// or not. Once it is gone it is the place where the army still takes it to be, or where
/// it died with nobody looking. False, for good, when the army sees that nothing is left.
bool aim_at_blip(const SimState& sim, i32 army, UnitCommand& order);

} // namespace osc::sim
