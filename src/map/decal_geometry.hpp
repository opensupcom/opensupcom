#pragma once

#include "core/types.hpp"
#include "map/heightmap.hpp"
#include "map/terrain.hpp"

#include <array>
#include <string>
#include <string_view>

namespace osc::map {

/// Retail's numbers (CWldTerrainDecal::Type).
enum class StaticDecalType : u32 {
    Undefined = 0,
    Albedo = 1,
    Normals = 2,
    WaterMask = 3,
    WaterAlbedo = 4,
    WaterNormals = 5,
    Glow = 6,
    NormalsAlpha = 7,
    GlowMask = 8,
};

/// With which of the renderer's passes a decal is drawn, by its type.
enum class StaticDecalPass : u8 {
    None,
    TerrainAlbedo,
    TerrainNormals,
    WaterMask,
    WaterAlbedo,
    WaterNormals,
    Glow,
    TerrainNormalsAlpha,
    GlowMask,
};

StaticDecalPass static_decal_pass(u32 decal_type);

/// The type by its name, which is CreateDecal's fifth argument: "Undefined", "Albedo",
/// "Normals", "Water Mask", "Water Albedo", "Water Normals", "Glow", "Alpha Normals", "Glow
/// Mask", in the order of the numbers (Moho 0x105bc750). In any case. A name that is not there
/// is 0 and draws nothing.
u32 static_decal_type_from_name(std::string_view name);

/// The file of a decal that a script makes (exe 0x0087e2bf). Empty stays empty, and a name that
/// begins with a slash stays as it is; else "/env/common/splats/" or "/env/common/decals/"
/// comes before it and ".dds" behind it.
std::string resolve_runtime_decal_texture(std::string_view name, bool is_splat);

/// What came of the test for distance.
struct StaticDecalLod {
    f32 alpha = 0.0f;
    bool visible = false;
};

/// Whether a decal is drawn, and how strongly. The input is how wide the view is at its depth
/// (Moho 0x103cb93c). Never beyond cut_off_lod. With a near limit it fades in over [near*0.5,
/// near], else out over [cutoff*0.5, cutoff]. Not drawn at an alpha of 1/255 or less.
StaticDecalLod static_decal_lod(f32 cut_off_lod, f32 near_cut_off_lod,
                                f32 lod_metric);

/// The whole ogrids a decal's turned rectangle reaches, cut to the map.
struct DecalBounds {
    i32 min_x = 0, max_x = -1;
    i32 min_z = 0, max_z = -1;
};
DecalBounds decal_footprint_bounds(const Heightmap& heightmap,
                                   const DecalInfo& decal);

/// Where a decal lies on the ground. It has no surface of its own: retail draws the ground's
/// triangles under it once more with its picture (exe 0x008118c0, for every decal that is not
/// flat), and so do we, for all of them, so that neither can come through the other and it goes
/// where the ground goes.
/// A point's place in the picture is (dot(from corner, across), dot(from corner, along)). The
/// position is the footprint's corner, not its middle.
struct DecalPlace {
    std::array<f32, 2> corner{}, across{}, along{};
    DecalBounds bounds; ///< nothing in it when no ground is under the decal
    bool empty() const {
        return bounds.min_x >= bounds.max_x || bounds.min_z >= bounds.max_z;
    }
    std::array<f32, 2> at(f32 x, f32 z) const {
        const f32 dx = x - corner[0], dz = z - corner[1];
        return {dx * across[0] + dz * across[1], dx * along[0] + dz * along[1]};
    }
};
DecalPlace decal_place(const Heightmap& heightmap, const DecalInfo& decal);

/// The position that a script gives is the middle of a decal, while a map's is its corner. The
/// original takes half of each turned side off (exe 0x00673f6f), and so does this.
DecalInfo runtime_decal_footprint(f32 centre_x, f32 centre_y, f32 centre_z,
                                  f32 rotation_y, f32 size_x, f32 size_z);

} // namespace osc::map
