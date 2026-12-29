#pragma once

#include "core/types.hpp"

#include <string>
#include <string_view>

namespace osc::map {
class Terrain;
}

namespace osc::sim {

/// What the starting layer of a unit is decided from: its blueprint's
/// `Footprint` and, for a unit without a motion type,
/// `Physics.BuildOnLayerCaps` as the occupancy caps
/// (RUnitBlueprintPhysics::ComputeDerivedQuantities, 0x1010de52). The caps are
/// ELayer bits, the ones layer_to_bit gives.
struct LayerFootprint {
    f32 size_x = 1, size_z = 1;
    f32 max_slope = 0;
    f32 min_water_depth = 0;
    f32 max_water_depth = 0;
    u8 occupancy_caps = 0x01; // LAYER_Land: the constructor's default
    bool experimental = false;
    bool ferry_beacon = false;
};

/// The layers a motion type moves on, as ELayer bits (the table at Moho
/// 0x10899f4c); 0 for a unit that does not move.
u8 motion_type_layers(std::string_view motion_type);

/// Moho::OCCUPY_MobileCheck (0x101532e0): the layers this footprint can stand
/// on at (x, z). Without the occupancy bitmaps, which only refuse a requested
/// layer.
u8 occupiable_layers(const LayerFootprint& fp, f32 x, f32 z,
                     const map::Terrain& terrain);

/// The layer a unit is created on (SupremeCommander.exe 0x00631800, called at 0x006ac5eb;
/// MohoEngine.dll 0x10214aa0): the requested one if the unit can stand on it
/// there, else what the footprint and the water say. `requested` is 0 when a
/// script gives none; a build task requests the builder's own layer
/// (exe 0x005fe745; Moho 0x101e4462).
std::string starting_layer(const LayerFootprint& fp, u8 requested, f32 x, f32 z,
                           const map::Terrain& terrain);

} // namespace osc::sim
