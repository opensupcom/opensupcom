#pragma once

#include "core/types.hpp"

#include <string>

struct lua_State;

namespace osc::sim {

struct GroundRect { f32 x0, z0, x1, z1; };

/// The ground something of a blueprint claims: its skirt, or its footprint where
/// it has none, counted from the cell its footprint begins in (exe 0x00525750).
struct Skirt {
    struct Side { f32 cells = 0, width = 0, shift = 0; } x, z;
    GroundRect at(f32 px, f32 pz) const;
};
/// `foot_only` asks for the footprint.
Skirt read_skirt(lua_State* L, const std::string& bp_id, bool foot_only = false);

} // namespace osc::sim
