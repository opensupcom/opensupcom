#include "sim/starting_layer.hpp"

#include "map/terrain.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace osc::sim {

namespace {
constexpr u8 kLand = 0x01, kSeabed = 0x02, kSub = 0x04, kWater = 0x08,
             kAir = 0x10;
} // namespace

u8 motion_type_layers(std::string_view motion_type) {
    if (motion_type == "RULEUMT_Land" || motion_type == "RULEUMT_Biped") return kLand;
    if (motion_type == "RULEUMT_Water") return kWater;
    if (motion_type == "RULEUMT_SurfacingSub") return kSub | kWater;
    if (motion_type == "RULEUMT_Amphibious") return kLand | kSeabed;
    if (motion_type == "RULEUMT_Hover" || motion_type == "RULEUMT_AmphibiousFloating")
        return kLand | kWater;
    if (motion_type == "RULEUMT_Air") return kAir;
    return 0;
}

u8 occupiable_layers(const LayerFootprint& fp, f32 x, f32 z,
                     const map::Terrain& terrain) {
    const int x0 = static_cast<int>(std::nearbyint(x - fp.size_x * 0.5f));
    const int z0 = static_cast<int>(std::nearbyint(z - fp.size_z * 0.5f));
    const int x1 = x0 + static_cast<int>(fp.size_x);
    const int z1 = z0 + static_cast<int>(fp.size_z);
    if (x0 < 0 || z0 < 0 || x1 >= static_cast<int>(terrain.map_width()) + 1 ||
        z1 >= static_cast<int>(terrain.map_height()) + 1)
        return 0;
    auto height = [&](int px, int pz) {
        return terrain.get_terrain_height(static_cast<f32>(px),
                                          static_cast<f32>(pz));
    };
    f32 lowest = std::numeric_limits<f32>::max();
    f32 highest = -lowest;
    f32 slope = 0;
    for (int pz = z0; pz <= z1; ++pz) {
        for (int px = x0; px <= x1; ++px) {
            const f32 h = height(px, pz);
            lowest = std::min(lowest, h);
            highest = std::max(highest, h);
            if (px < x1) slope = std::max(slope, std::fabs(height(px + 1, pz) - h));
            if (pz < z1) slope = std::max(slope, std::fabs(height(px, pz + 1) - h));
        }
    }
    const f32 water = terrain.has_water() ? terrain.water_elevation() : -10000.0f;
    f32 max_depth = fp.max_water_depth;
    if ((fp.occupancy_caps & kSeabed) && max_depth == 0)
        max_depth = std::numeric_limits<f32>::max(); // 0x1010de78
    u8 layers = fp.occupancy_caps;
    if (fp.min_water_depth > water - highest)
        layers &= static_cast<u8>(~(kSeabed | kSub | kWater));
    if (water - lowest > max_depth) layers &= static_cast<u8>(~(kLand | kSeabed));
    if ((layers & (kLand | kSeabed)) && fp.max_slope != 0 && slope > fp.max_slope)
        layers &= static_cast<u8>(~(kLand | kSeabed));
    return layers;
}

std::string starting_layer(const LayerFootprint& fp, u8 requested, f32 x, f32 z,
                           const map::Terrain& terrain) {
    auto name = [](u8 bit) {
        switch (bit) {
            case kSeabed: return "Seabed";
            case kSub:    return "Sub";
            case kWater:  return "Water";
            case kAir:    return "Air";
            default:      return "Land";
        }
    };
    const u8 layers = occupiable_layers(fp, x, z, terrain);
    if (requested & layers) return name(requested);
    if (layers & kAir) return fp.experimental ? "Land" : "Air";
    if (!terrain.has_water() ||
        terrain.water_elevation() <= terrain.get_terrain_height(x, z))
        return "Land";
    if ((fp.occupancy_caps & kSub) && !fp.experimental) return "Sub";
    if (!(fp.occupancy_caps & kWater) && !fp.ferry_beacon) return "Seabed";
    return "Water";
}

} // namespace osc::sim
