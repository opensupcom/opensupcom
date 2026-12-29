#pragma once

#include "core/types.hpp"

#include <cmath>
#include <string_view>

namespace osc::map {

/// Movement layers as the original numbers them (ELayer; the constants at the
/// top of /lua/footprints.lua).
enum LayerBits : u8 {
    kLayerLand = 0x01,
    kLayerSeabed = 0x02,
    kLayerSub = 0x04,
    kLayerWater = 0x08,
    kLayerAir = 0x10,
};

/// The layers a motion type moves on (Moho 0x10899f4c). None for what does not move and what
/// flies: those never look for ground to walk.
constexpr u8 walked_layers(std::string_view motion_type) {
    if (motion_type == "RULEUMT_Land" || motion_type == "RULEUMT_Biped") return kLayerLand;
    if (motion_type == "RULEUMT_Water") return kLayerWater;
    if (motion_type == "RULEUMT_SurfacingSub") return kLayerSub | kLayerWater;
    if (motion_type == "RULEUMT_Amphibious") return kLayerLand | kLayerSeabed;
    if (motion_type == "RULEUMT_Hover" || motion_type == "RULEUMT_AmphibiousFloating")
        return kLayerLand | kLayerWater;
    return 0;
}

/// A square of one by one on the map, the unit everything about standing and
/// walking is counted in. For a body it is the corner its footprint starts at.
struct Ogrid {
    i32 x = 0, z = 0;
    friend bool operator==(const Ogrid&, const Ogrid&) = default;
};

/// Ogrids, far edges excluded.
struct OgridRect {
    i32 x0 = 0, z0 = 0, x1 = 0, z1 = 0;
    bool empty() const { return x0 >= x1 || z0 >= z1; }
    bool contains(Ogrid o) const { return o.x >= x0 && o.x < x1 && o.z >= z0 && o.z < z1; }
    friend bool operator==(const OgridRect&, const OgridRect&) = default;
};

/// What a body needs of the ground: Moho::SFootprint, sixteen bytes that a
/// mobile unit takes from its entry in /lua/footprints.lua and a unit that
/// cannot move from its own blueprint. A limit left out is 0; a MaxSlope of 0
/// asks nothing of the slope.
struct Footprint {
    u8 size_x = 1, size_z = 1;
    u8 caps = 0;  // LayerBits it can stand on
    u8 flags = 0; // bit 0: IgnoreStructures
    f32 max_slope = 0;
    f32 min_water_depth = 0;
    f32 max_water_depth = 0;

    bool ignores_structures() const { return (flags & 1) != 0; }

    /// The ogrid a body centred on (x, z) stands on. FISTP: nearest, ties to even.
    Ogrid origin(f32 x, f32 z) const {
        return {static_cast<i32>(std::nearbyint(x - static_cast<f32>(size_x) * 0.5f)),
                static_cast<i32>(std::nearbyint(z - static_cast<f32>(size_z) * 0.5f))};
    }
    /// The middle of a body that stands on `o` (Moho::COORDS_ToWorldPos).
    f32 centre_x(Ogrid o) const { return static_cast<f32>(o.x) + static_cast<f32>(size_x) * 0.5f; }
    f32 centre_z(Ogrid o) const { return static_cast<f32>(o.z) + static_cast<f32>(size_z) * 0.5f; }
    OgridRect rect(Ogrid o) const { return {o.x, o.z, o.x + size_x, o.z + size_z}; }

    friend bool operator==(const Footprint&, const Footprint&) = default;
};

} // namespace osc::map
