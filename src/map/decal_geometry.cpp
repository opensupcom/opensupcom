#include "map/decal_geometry.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>

namespace osc::map {

DecalBounds decal_footprint_bounds(const Heightmap& hm, const DecalInfo& d) {
    const f32 c = std::cos(d.rotation_y);
    const f32 s = std::sin(d.rotation_y);
    // The position is the corner, not the middle (Moho 0x10343590). The other corners are that
    // plus the two turned sides and their sum.
    const std::array<f32, 4> offsets_x{
        0.0f, d.scale_x * c, -d.scale_z * s,
        d.scale_x * c - d.scale_z * s};
    const std::array<f32, 4> offsets_z{
        0.0f, d.scale_x * s, d.scale_z * c,
        d.scale_x * s + d.scale_z * c};
    const auto [min_x, max_x] =
        std::minmax_element(offsets_x.begin(), offsets_x.end());
    const auto [min_z, max_z] =
        std::minmax_element(offsets_z.begin(), offsets_z.end());

    DecalBounds b;
    b.min_x = std::max<i32>(0, static_cast<i32>(
                                    std::floor(d.position_x + *min_x)));
    b.max_x = std::min<i32>(static_cast<i32>(hm.map_width()), static_cast<i32>(
                                    std::ceil(d.position_x + *max_x)));
    b.min_z = std::max<i32>(0, static_cast<i32>(
                                    std::floor(d.position_z + *min_z)));
    b.max_z = std::min<i32>(static_cast<i32>(hm.map_height()), static_cast<i32>(
                                    std::ceil(d.position_z + *max_z)));
    return b;
}

DecalPlace decal_place(const Heightmap& hm, const DecalInfo& d) {
    DecalPlace out;
    if (!std::isfinite(d.position_x) || !std::isfinite(d.position_z) ||
        !std::isfinite(d.scale_x) || !std::isfinite(d.scale_z) ||
        std::abs(d.scale_x) <= 1.0e-6f || std::abs(d.scale_z) <= 1.0e-6f)
        return out;
    const f32 c = std::cos(d.rotation_y);
    const f32 s = std::sin(d.rotation_y);
    out.corner = {d.position_x, d.position_z};
    out.across = {c / d.scale_x, s / d.scale_x};
    out.along = {-s / d.scale_z, c / d.scale_z};
    out.bounds = decal_footprint_bounds(hm, d);
    return out;
}

StaticDecalPass static_decal_pass(u32 decal_type) {
    switch (static_cast<StaticDecalType>(decal_type)) {
    case StaticDecalType::Albedo:       return StaticDecalPass::TerrainAlbedo;
    case StaticDecalType::Normals:      return StaticDecalPass::TerrainNormals;
    case StaticDecalType::WaterMask:    return StaticDecalPass::WaterMask;
    case StaticDecalType::WaterAlbedo:  return StaticDecalPass::WaterAlbedo;
    case StaticDecalType::WaterNormals: return StaticDecalPass::WaterNormals;
    case StaticDecalType::Glow:         return StaticDecalPass::Glow;
    case StaticDecalType::NormalsAlpha: return StaticDecalPass::TerrainNormalsAlpha;
    case StaticDecalType::GlowMask:     return StaticDecalPass::GlowMask;
    case StaticDecalType::Undefined:    return StaticDecalPass::None;
    }
    return StaticDecalPass::None;
}

u32 static_decal_type_from_name(std::string_view name) {
    static constexpr std::array<std::string_view, 9> kNames{
        "undefined",    "albedo",        "normals",
        "water mask",   "water albedo",  "water normals",
        "glow",         "alpha normals", "glow mask"};
    std::string folded;
    folded.reserve(name.size());
    for (char c : name)
        folded.push_back(static_cast<char>(
            std::tolower(static_cast<unsigned char>(c))));
    for (u32 i = 1; i < kNames.size(); ++i)
        if (folded == kNames[i]) return i;
    return 0;
}

std::string resolve_runtime_decal_texture(std::string_view name,
                                          bool is_splat) {
    if (name.empty()) return std::string();
    if (name.front() == '/' || name.front() == '\\')
        return std::string(name);
    std::string out(is_splat ? "/env/common/splats/" : "/env/common/decals/");
    out.append(name);
    out.append(".dds");
    return out;
}

StaticDecalLod static_decal_lod(f32 cut_off_lod, f32 near_cut_off_lod,
                                f32 lod_metric) {
    StaticDecalLod result;
    if (!std::isfinite(cut_off_lod) || !std::isfinite(near_cut_off_lod) ||
        !std::isfinite(lod_metric) || !(cut_off_lod > 0.0f) ||
        lod_metric > cut_off_lod)
        return result;

    constexpr f32 fade_fraction = 0.5f; // ren_DecalFadeFraction, 0x10898c30
    if (near_cut_off_lod > 0.0f) {
        const f32 start = near_cut_off_lod * fade_fraction;
        const f32 width = near_cut_off_lod - start;
        result.alpha = width > 0.0f
            ? std::clamp((lod_metric - start) / width, 0.0f, 1.0f)
            : 1.0f;
    } else {
        const f32 start = cut_off_lod * fade_fraction;
        const f32 width = cut_off_lod - start;
        result.alpha = width > 0.0f
            ? 1.0f - std::clamp((lod_metric - start) / width, 0.0f, 1.0f)
            : 0.0f;
    }

    result.visible = result.alpha > (1.0f / 255.0f);
    return result;
}

DecalInfo runtime_decal_footprint(f32 centre_x, f32 centre_y, f32 centre_z,
                                  f32 rotation_y, f32 size_x, f32 size_z) {
    const f32 c = std::cos(rotation_y);
    const f32 s = std::sin(rotation_y);
    // The middle is the corner + (axisX + axisZ) / 2, with axisX = (c, s) * size_x and axisZ =
    // (-s, c) * size_z.
    DecalInfo out{};
    out.position_x = centre_x - 0.5f * size_x * c + 0.5f * size_z * s;
    out.position_y = centre_y;
    out.position_z = centre_z - 0.5f * size_x * s - 0.5f * size_z * c;
    out.scale_x = size_x;
    out.scale_y = 1.0f;
    out.scale_z = size_z;
    out.rotation_y = rotation_y;
    return out;
}

} // namespace osc::map
