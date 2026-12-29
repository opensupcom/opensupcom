#pragma once

#include "core/types.hpp"

#include <array>

namespace osc::map {

/// How a map wants to be drawn as a map: the number of contour lines and the five colours of
/// its heights, from version 56 of the .scmap on. The values here are what retail gives an
/// older file (exe 0x008a7e0c, Moho 0x1046376c).
struct ContourMap {
    enum Color { Abyss, Deep, Shallows, LandLow, LandHigh, COUNT };
    i32 lines = 20;
    std::array<u32, COUNT> argb = {0xFF0E3EFFu, 0xFF215CFFu, 0xFF4785FFu,
                                   0xFF4C9D32u, 0xFFFFFFFFu};
};

} // namespace osc::map
