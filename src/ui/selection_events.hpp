#pragma once
/// Telling the shipped interface that the selection changed.

#include "core/types.hpp"

#include <set>

struct lua_State;

namespace osc::ui {

/// Calls OnSelectionChanged when `selected` is not `announced`, which is brought up to date, or
/// when `refresh` asks for it, because adjacency, cargo and upgrades change what a unit shows.
/// Twice a frame: after the input, and before any script of the interface runs, because a unit
/// that has died must be gone from the selection by then (Moho 0x10481320).
void announce_selection(lua_State* L, const std::set<u32>& selected,
                        bool refresh, std::set<u32>& announced);

} // namespace osc::ui
