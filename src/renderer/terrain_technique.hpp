#pragma once

#include "core/types.hpp"

#include <string_view>

namespace osc::renderer {

/// The composite techniques of the shipped terrain.fx. The value goes to terrain_frag /
/// terrain_normal_frag as a push constant.
enum class TerrainTechnique : u32 {
    TTerrain = 0,     ///< four strata, scalar sun glint
    TTerrainXP = 1,   ///< eight strata, coloured sun glint
    TTerrainGlow = 2, ///< TTerrain with a moving, glowing second stratum
};

/// The technique a .scmap names. Retail draws a name that terrain.fx does not mark `usage =
/// "composite"` with TTerrain (Moho 0x10461080). `known` says whether we have the program:
/// FAF's terrain.fx adds 30 more, and those are drawn with TTerrainXP, whose texture slots they
/// use.
struct TerrainTechniqueChoice {
    TerrainTechnique technique = TerrainTechnique::TTerrain;
    bool known = false;
};
TerrainTechniqueChoice terrain_technique(std::string_view name);

} // namespace osc::renderer
