#pragma once
/// What armies are painted with. The one place that knows: the sim keeps the table, a brain
/// has its colour from it, and whatever draws or names a colour asks the brain.

#include "core/color.hpp"
#include "core/types.hpp"

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace osc::sim {

using ArmyColor = std::array<u8, 3>;

/// `GameColors` of the mounted /lua/gameColors.lua, as it is written there (exe 0x0050d2e4).
/// The two games have different ones. Read by lua::read_game_colors.
struct GameColors {
    std::vector<std::string> player; ///< PlayerColors: units, icons, `color` (0x0050d3b0)
    std::vector<std::string> army;   ///< ArmyColors: `iconColor` (0x0050d470)
    std::string civilian;            ///< CivilianArmyColor, for both (0x0050d6b0)
};

inline std::optional<ArmyColor> army_color(std::string_view text) {
    const auto argb = core::decode_color(text);
    if (!argb) return std::nullopt;
    return ArmyColor{static_cast<u8>(*argb >> 16), static_cast<u8>(*argb >> 8), static_cast<u8>(*argb)};
}

/// The colour of a number of the lobby, which counts from 1. Nothing for one that is not
/// there: the original raises an error (0x004b988b).
inline std::optional<ArmyColor> army_color(const std::vector<std::string>& colors, i32 number) {
    if (number < 1 || static_cast<size_t>(number) > colors.size()) return std::nullopt;
    return army_color(colors[static_cast<size_t>(number) - 1]);
}

} // namespace osc::sim
