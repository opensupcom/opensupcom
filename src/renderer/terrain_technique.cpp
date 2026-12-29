#include "renderer/terrain_technique.hpp"

#include <algorithm>
#include <cctype>

namespace osc::renderer {

TerrainTechniqueChoice terrain_technique(std::string_view name) {
    if (name == "TTerrain") return {TerrainTechnique::TTerrain, true};
    if (name == "TTerrainXP") return {TerrainTechnique::TTerrainXP, true};
    if (name == "TTerrainGlow") return {TerrainTechnique::TTerrainGlow, true};
    // FAF: TTerrainXPExt and Terrain000 to Terrain301, some with a B.
    constexpr std::string_view kFaf = "Terrain";
    const bool numbered =
        name.size() >= kFaf.size() + 3 && name.substr(0, kFaf.size()) == kFaf &&
        std::all_of(name.begin() + kFaf.size(), name.begin() + kFaf.size() + 3,
                    [](unsigned char c) { return std::isdigit(c) != 0; });
    if (numbered || name == "TTerrainXPExt")
        return {TerrainTechnique::TTerrainXP, false};
    return {TerrainTechnique::TTerrain, false};
}

} // namespace osc::renderer
