#pragma once
/// The one place a script's colour string is read.

#include "core/types.hpp"

#include <array>
#include <optional>
#include <string_view>
#include <vector>

namespace osc::core {

/// 0xAARRGGBB for a colour name (any case), "RRGGBB" (opaque) or "AARRGGBB";
/// nothing for anything else. Retail SCR_DecodeColor, EXE 0x4b96b0.
std::optional<u32> decode_color(std::string_view text);

/// {r, g, b, a} in 0..1.
std::array<f32, 4> color_components(u32 argb);

/// The names decode_color knows, in the order retail lists them.
const std::vector<std::string_view>& color_names();

} // namespace osc::core
