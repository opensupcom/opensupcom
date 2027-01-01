#include "map/scmap_parser.hpp"
#include "core/maths.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <span>
#include <string>
#include <utility>

namespace osc::map {

namespace {

class BinaryReader {
public:
    BinaryReader(const u8* data, size_t size)
        : data_(data), size_(size), pos_(0) {}

    bool has_remaining(size_t bytes) const { return pos_ + bytes <= size_; }
    size_t position() const { return pos_; }
    size_t remaining() const { return size_ - pos_; }

    /// Could `count` records of at least `smallest` bytes each still follow? The only limit for
    /// a number out of the file: real maps have tens of thousands of some things.
    bool can_hold(size_t count, size_t smallest) const {
        return count <= remaining() / smallest;
    }

    i32 read_i32() {
        i32 val;
        std::memcpy(&val, data_ + pos_, 4);
        pos_ += 4;
        return val;
    }

    u32 read_u32() {
        u32 val;
        std::memcpy(&val, data_ + pos_, 4);
        pos_ += 4;
        return val;
    }

    i16 read_i16() {
        i16 val;
        std::memcpy(&val, data_ + pos_, 2);
        pos_ += 2;
        return val;
    }

    u16 read_u16() {
        u16 val;
        std::memcpy(&val, data_ + pos_, 2);
        pos_ += 2;
        return val;
    }

    f32 read_f32() {
        f32 val;
        std::memcpy(&val, data_ + pos_, 4);
        pos_ += 4;
        return val;
    }

    u8 read_u8() {
        return data_[pos_++];
    }

    void skip(size_t bytes) {
        pos_ += bytes;
    }

    /// Without its 0 at the end.
    std::string read_cstring() {
        std::string result;
        while (pos_ < size_ && data_[pos_] != 0) {
            result.push_back(static_cast<char>(data_[pos_++]));
        }
        if (pos_ < size_) pos_++; // skip null terminator
        return result;
    }

    /// As many as there are.
    std::vector<char> read_bytes(size_t count) {
        size_t avail = (pos_ < size_) ? (size_ - pos_) : 0;
        count = std::min(count, avail);
        std::vector<char> result(count);
        if (count > 0)
            std::memcpy(result.data(), data_ + pos_, count);
        pos_ += count;
        return result;
    }

    std::vector<i16> read_i16_array(size_t count) {
        std::vector<i16> result(count);
        std::memcpy(result.data(), data_ + pos_, count * sizeof(i16));
        pos_ += count * sizeof(i16);
        return result;
    }

    std::vector<u16> read_u16_array(size_t count) {
        std::vector<u16> result(count);
        std::memcpy(result.data(), data_ + pos_, count * sizeof(u16));
        pos_ += count * sizeof(u16);
        return result;
    }

    const u8* data_at(size_t offset) const { return data_ + offset; }

private:
    const u8* data_;
    size_t size_;
    size_t pos_;
};

/// From behind the water's heights to the props, and takes along what the renderer needs. What
/// a version has is in Moho 0x10462fb0 and exe 0x008a7780. False if the file ends too early.
bool skip_to_props(BinaryReader& r, i32 version_minor, u32 map_width, u32 map_height,
                   bool has_water, ScmapData& result) {
    // -- Water --
    // Always there, also on a dry map; `hasWater` is only for the renderer.
    {
        auto& wp = result.water_props;
        wp.surface_elevation = result.water_elevation;
        wp.deep_elevation = result.water_deep_elevation;
        wp.abyss_elevation = result.water_abyss_elevation;

        // 20 floats: surfaceColor(3), colorLerpMin, colorLerpMax, refraction, fresnelBias,
        // fresnelPower, reflectionUnit, reflectionSky, sunShininess, sunStrength,
        // sunDirection(3), sunColor(3), reflectionSun, sunGlow.
        if (!r.has_remaining(80)) return false;
        for (int i = 0; i < 3; i++) wp.surface_color[i] = r.read_f32();
        wp.color_lerp_min = r.read_f32();
        wp.color_lerp_max = r.read_f32();
        wp.refraction = r.read_f32();
        wp.fresnel_bias = r.read_f32();
        wp.fresnel_power = r.read_f32();
        wp.reflection_unit = r.read_f32();
        wp.reflection_sky = r.read_f32();
        wp.sun_shininess = r.read_f32();
        wp.sun_strength = r.read_f32();
        for (int i = 0; i < 3; i++) wp.sun_direction[i] = r.read_f32();
        for (int i = 0; i < 3; i++) wp.sun_color[i] = r.read_f32();
        wp.reflection_sun = r.read_f32();
        wp.sun_glow = r.read_f32();

        // The pictures of the sky and of the colors by depth
        wp.cubemap_path = r.read_cstring();
        wp.ramp_path = r.read_cstring();

        // Four numbers for the waves
        if (!r.has_remaining(16)) return false;
        for (int i = 0; i < 4; i++) wp.wave_frequencies[i] = r.read_f32();

        // Four pictures of waves: scaleX, scaleY, path
        for (int i = 0; i < 4; i++) {
            if (!r.has_remaining(8)) return false;
            wp.wave_textures[i].scale_x = r.read_f32();
            wp.wave_textures[i].scale_y = r.read_f32();
            wp.wave_textures[i].path = r.read_cstring();
        }
        // Used only when the map has water.
        wp.present = has_water;
        // -- Waves at the shore --
        if (!r.has_remaining(4)) return false;
        u32 wave_gen_count = r.read_u32();
        // 2 strings of at least one byte, and 68 bytes.
        if (!r.can_hold(wave_gen_count, 70)) return false;
        for (u32 i = 0; i < wave_gen_count; i++) {
            r.read_cstring(); // texture name
            r.read_cstring(); // ramp name
            // position(3f) + rotation(f) + velocity(3f) + 10 floats
            if (!r.has_remaining(68)) return false;
            r.skip(68);
        }
    }

    // -- Colours of the contour map: 6 values, and one more from 57 on --
    const size_t contour_bytes = version_minor >= 57 ? 28
                               : version_minor >= 56 ? 24 : 0;
    if (!r.has_remaining(contour_bytes)) return false;
    if (contour_bytes != 0) {
        result.contour.lines = r.read_i32();
        for (u32& argb : result.contour.argb) argb = r.read_u32();
        r.skip(contour_bytes - 24);
    }

    // -- The ground's textures --
    if (version_minor >= 54) {
        result.strata.resize(10);
        for (int i = 0; i < 10; i++) {
            result.strata[i].albedo_path = r.read_cstring();
            if (!r.has_remaining(4)) return false;
            result.strata[i].albedo_scale = r.read_f32();
        }
        for (int i = 0; i < 9; i++) {
            result.strata[i].normal_path = r.read_cstring();
            if (!r.has_remaining(4)) return false;
            result.strata[i].normal_scale = r.read_f32();
        }
    } else {
        // Tileset name and a count, neither of them used: retail reads the
        // lowest four strata, one more and the upper one, always (0x10465177).
        r.read_cstring();
        if (!r.has_remaining(4)) return false;
        r.skip(4);
        result.strata.resize(10);
        for (int layer : {0, 1, 2, 3, 4, 9}) {
            auto& stratum = result.strata[layer];
            stratum.albedo_path = r.read_cstring();
            std::string normal = r.read_cstring();
            if (!r.has_remaining(8)) return false;
            stratum.albedo_scale = r.read_f32();
            const f32 normal_scale = r.read_f32();
            if (layer == 9) continue; // the upper stratum has no normal map
            stratum.normal_path = std::move(normal);
            stratum.normal_scale = normal_scale;
        }
    }

    if (!r.has_remaining(8)) return false;
    r.skip(8);

    // -- Decals --
    if (!r.has_remaining(4)) return false;
    u32 decal_count = r.read_u32();
    // 3 ids, 2 text lengths, 12 fields
    if (!r.can_hold(decal_count, 68)) return false;
    result.decals.reserve(decal_count);
    auto normalize_path = [](std::string& s) {
        for (char& c : s)
            if (c == '\\') c = '/';
    };
    for (u32 i = 0; i < decal_count; i++) {
        ScmapDecal d;
        // decalId(u32) + decalType(u32) + unknown(u32)
        if (!r.has_remaining(12)) return false;
        d.decal_id = r.read_u32();
        d.decal_type = r.read_u32();
        r.read_u32(); // unknown
        // texture1: length-prefixed
        if (!r.has_remaining(4)) return false;
        u32 tex1_len = r.read_u32();
        if (!r.has_remaining(tex1_len)) return false;
        if (tex1_len > 0) {
            d.texture1_path.assign(
                reinterpret_cast<const char*>(r.data_at(r.position())),
                tex1_len);
            r.skip(tex1_len);
            normalize_path(d.texture1_path);
        }
        // texture2: length-prefixed
        if (!r.has_remaining(4)) return false;
        u32 tex2_len = r.read_u32();
        if (tex2_len > 0) {
            if (!r.has_remaining(tex2_len)) return false;
            d.texture2_path.assign(
                reinterpret_cast<const char*>(r.data_at(r.position())),
                tex2_len);
            r.skip(tex2_len);
            normalize_path(d.texture2_path);
        }
        // scale(3f) + position(3f) + rotation(3f) + cutOffLOD(f) + nearCutOffLOD(f) + removeTick(u32)
        if (!r.has_remaining(48)) return false;
        d.scale_x = r.read_f32(); d.scale_y = r.read_f32(); d.scale_z = r.read_f32();
        d.position_x = r.read_f32(); d.position_y = r.read_f32(); d.position_z = r.read_f32();
        d.rotation_x = r.read_f32(); d.rotation_y = r.read_f32(); d.rotation_z = r.read_f32();
        d.cut_off_lod = r.read_f32();
        d.near_cut_off_lod = r.read_f32();
        d.remove_tick = r.read_u32();
        result.decals.push_back(std::move(d));
    }

    // -- Groups of decals --
    if (!r.has_remaining(4)) return false;
    u32 decal_group_count = r.read_u32();
    // id, name, entry count
    if (!r.can_hold(decal_group_count, 9)) return false;
    result.decal_groups.reserve(decal_group_count);
    for (u32 i = 0; i < decal_group_count; i++) {
        if (!r.has_remaining(4)) return false;
        ScmapDecalGroup group;
        group.group_id = r.read_u32();
        group.name = r.read_cstring();
        if (!r.has_remaining(4)) return false;
        u32 entry_count = r.read_u32();
        if (!r.can_hold(entry_count, 4)) return false;
        group.decal_ids.reserve(entry_count);
        for (u32 entry = 0; entry < entry_count; ++entry)
            group.decal_ids.push_back(r.read_u32());
        result.decal_groups.push_back(std::move(group));
    }

    // -- Normal maps (width, height, count, DDS files with their length) --
    if (!r.has_remaining(12)) return false;
    r.skip(8); // width + height
    u32 normal_map_count = r.read_u32();
    if (!r.can_hold(normal_map_count, 4)) return false;
    for (u32 i = 0; i < normal_map_count; i++) {
        if (!r.has_remaining(4)) return false;
        u32 data_len = r.read_u32();
        if (!r.has_remaining(data_len)) return false;
        r.skip(data_len);
    }

    // -- Masks of the ground's textures, and the water map (DDS files with their length) --
    const auto read_blob = [&](std::vector<char>* keep) {
        if (!r.has_remaining(4)) return false;
        const u32 len = r.read_u32();
        if (!r.has_remaining(len)) return false;
        if (keep) *keep = r.read_bytes(len);
        else r.skip(len);
        return true;
    };
    if (version_minor >= 54) {
        if (!read_blob(&result.blend_dds_0)) return false;
        if (!read_blob(&result.blend_dds_1)) return false;
    } else {
        // One mask for all strata: retail makes both of its masks from the
        // first of these and leaves the rest (0x10463ba4).
        if (!r.has_remaining(4)) return false;
        const u32 mask_count = r.read_u32();
        if (!r.can_hold(mask_count, 4)) return false;
        for (u32 i = 0; i < mask_count; i++)
            if (!read_blob(i == 0 ? &result.blend_dds_0 : nullptr)) return false;
        result.blend_dds_1 = result.blend_dds_0;
    }
    if (!r.has_remaining(4)) return false;
    const u32 water_map_count = r.read_u32();
    if (!r.can_hold(water_map_count, 4)) return false;
    for (u32 i = 0; i < water_map_count; i++)
        if (!read_blob(nullptr)) return false;

    // -- Water maps: 3 * (map_width/2 * map_height/2) bytes --
    size_t water_map_size = static_cast<size_t>(map_width / 2) *
                            static_cast<size_t>(map_height / 2);
    size_t total_water_maps = water_map_size * 3; // foam + flatness + depth bias
    if (!r.has_remaining(total_water_maps)) return false;
    auto read_water_map = [&](std::vector<u8>& dst) {
        const u8* src = r.data_at(r.position());
        dst.assign(src, src + water_map_size);
        r.skip(water_map_size);
    };
    read_water_map(result.water_foam);
    read_water_map(result.water_flatness);
    read_water_map(result.water_depth_bias);

    // -- Types of ground: map_width * map_height bytes --
    // One TypeCode for each ogrid, row by row.
    size_t terrain_type_size = static_cast<size_t>(map_width) *
                               static_cast<size_t>(map_height);
    if (!r.has_remaining(terrain_type_size)) return false;
    {
        const u8* src = r.data_at(r.position());
        result.terrain_types.assign(src, src + terrain_type_size);
        r.skip(terrain_type_size);
    }

    if (version_minor < 53) {
        r.read_cstring(); // two names nobody uses
        r.read_cstring();
    }

    // -- The sky (Moho 0x103dfec0) --
    if (version_minor >= 58) {
        auto& sky = result.sky;
        const auto read_floats = [&](std::span<f32> into) {
            for (f32& f : into) f = r.read_f32();
        };
        if (!r.has_remaining(64)) return false;
        read_floats(sky.center);
        for (f32* f : {&sky.base, &sky.radius, &sky.angle}) *f = r.read_f32();
        sky.columns = r.read_i32();
        sky.rows = r.read_i32();
        sky.height = r.read_f32();
        read_floats(sky.horizon);
        read_floats(sky.zenith);
        sky.planet_glow = r.read_f32();
        sky.planet_picture = r.read_cstring();
        sky.planet_glow_picture = r.read_cstring();
        if (!r.has_remaining(4)) return false;
        const u32 planet_count = r.read_u32();
        if (!r.can_hold(planet_count, sizeof(Sky::Planet))) return false;
        sky.planets.resize(planet_count);
        for (auto& planet : sky.planets) {
            read_floats(planet.position);
            planet.turn = r.read_f32();
            read_floats(planet.size);
            read_floats(planet.part_at);
            read_floats(planet.part);
        }
        // The pictures of a second kind of cloud, which no map has and the exe never draws: it
        // hands over an empty list of them (0x007fdce6).
        for (int i = 0; i < 3; i++) r.read_cstring();
        if (!r.has_remaining(16)) return false;
        sky.cloud_strength = r.read_f32();
        read_floats(sky.cloud_color);
        sky.cloud_picture = r.read_cstring();
        if (!r.has_remaining(84)) return false;
        r.skip(4); // how many layers; there are four
        for (auto& layer : sky.clouds) {
            read_floats(layer.frequency);
            layer.speed = r.read_f32();
            read_floats(layer.direction);
        }
    } else {
        // Over the whole of an older map, from its water or its lowest ground on (0x1046418b).
        auto& sky = result.sky;
        const f32 half_x = static_cast<f32>(map_width) * 0.5f, half_z = static_cast<f32>(map_height) * 0.5f;
        sky.center = {half_x, 0, half_z};
        sky.radius = maths::length(half_x, half_z) / maths::cos(sky.angle);
        sky.base = has_water ? result.water_elevation
                             : static_cast<f32>(*std::min_element(result.heightmap.begin(), result.heightmap.end())) *
                                   result.height_scale;
    }

    // -- Decals of the contour map (Moho 0x1039aec0) --
    if (version_minor >= 59) {
        if (!r.has_remaining(4)) return false;
        const u32 batch_count = r.read_u32();
        // a name and a count
        if (!r.can_hold(batch_count, 5)) return false;
        for (u32 i = 0; i < batch_count; i++) {
            r.read_cstring();
            if (!r.has_remaining(4)) return false;
            const u32 decal_count = r.read_u32();
            if (!r.can_hold(decal_count, 36)) return false;
            r.skip(static_cast<size_t>(decal_count) * 36);
        }
    }

    return true;
}

} // namespace

Result<ScmapData> parse_scmap(const std::vector<u8>& file_data) {
    if (file_data.size() < 30) {
        return Error("SCMAP file too small");
    }

    BinaryReader r(file_data.data(), file_data.size());

    // -- The head --
    // "Map\x1a"
    u8 magic[4];
    magic[0] = r.read_u8();
    magic[1] = r.read_u8();
    magic[2] = r.read_u8();
    magic[3] = r.read_u8();
    if (magic[0] != 'M' || magic[1] != 'a' || magic[2] != 'p' ||
        magic[3] != 0x1a) {
        return Error("Invalid SCMAP magic (expected 'Map\\x1a')");
    }

    i32 version_major = r.read_i32();
    (void)version_major;

    r.skip(4); // unknown
    r.skip(4); // unknown

    f32 scaled_width = r.read_f32();
    f32 scaled_height = r.read_f32();
    (void)scaled_width;
    (void)scaled_height;

    r.skip(4); // unknown
    r.skip(2); // unknown (int16)

    // -- A picture of the map --
    if (!r.has_remaining(4)) return Error("SCMAP truncated before preview length");
    i32 preview_length = r.read_i32();
    if (preview_length < 0 || !r.has_remaining(static_cast<size_t>(preview_length))) {
        return Error("SCMAP invalid preview image length");
    }
    auto preview_dds = r.read_bytes(static_cast<size_t>(preview_length));

    // -- Version and size --
    if (!r.has_remaining(16)) return Error("SCMAP truncated before dimensions");
    i32 version_minor = r.read_i32();
    if (version_minor < 51)
        return Error("SCMAP version " + std::to_string(version_minor) +
                     " is older than the game reads");
    u32 map_width = static_cast<u32>(r.read_i32());
    u32 map_height = static_cast<u32>(r.read_i32());

    // No map is that large.
    if (map_width == 0 || map_height == 0 || map_width > 4096 ||
        map_height > 4096) {
        return Error("SCMAP invalid dimensions: " + std::to_string(map_width) +
                     "x" + std::to_string(map_height));
    }

    // -- Heights --
    f32 height_scale = r.read_f32();
    size_t grid_w = static_cast<size_t>(map_width) + 1;
    size_t grid_h = static_cast<size_t>(map_height) + 1;
    size_t heightmap_count = grid_w * grid_h;
    size_t heightmap_bytes = heightmap_count * 2;

    if (!r.has_remaining(heightmap_bytes)) {
        return Error("SCMAP truncated in heightmap data (need " +
                     std::to_string(heightmap_bytes) + " bytes, have " +
                     std::to_string(r.remaining()) + ")");
    }
    std::vector<u16> heightmap = r.read_u16_array(heightmap_count);

    // -- Names of shaders and pictures --
    // From 54 on a byte, then shader, background and sky, then the number of cubemaps.
    if (version_minor >= 54) {
        if (!r.has_remaining(1)) return Error("SCMAP truncated before shader section");
        r.skip(1);
    }

    std::string terrain_shader = r.read_cstring();
    r.read_cstring(); // background texture: the exe never draws it
    r.read_cstring(); // sky cubemap

    // Name and file of each. Before version 55 there is one, and only its file is written.
    std::vector<std::pair<std::string, std::string>> env_cubemaps;
    i32 env_cubemap_count = 0;
    if (version_minor < 55) {
        env_cubemaps.emplace_back("<default>", r.read_cstring());
    } else {
        if (!r.has_remaining(4)) return Error("SCMAP truncated before env cubemap count");
        env_cubemap_count = r.read_i32();
    }
    if (env_cubemap_count < 0 ||
        !r.can_hold(static_cast<size_t>(env_cubemap_count), 2)) {
        return Error("SCMAP invalid env cubemap count: " + std::to_string(env_cubemap_count));
    }
    for (i32 i = 0; i < env_cubemap_count; i++) {
        std::string name = r.read_cstring();
        std::string file = r.read_cstring();
        if (!file.empty()) env_cubemaps.emplace_back(name, file);
    }

    // The light, 23 floats: multiplier, sunDirection(3), sunAmbience(3), sunColor(3),
    // shadowFillColor(3), specularColor(4), bloom, fogColor(3), fogStart, fogEnd.
    if (!r.has_remaining(92)) return Error("SCMAP truncated before lighting data");
    ScmapLighting lighting;
    lighting.lighting_multiplier = r.read_f32();
    for (int i = 0; i < 3; i++) lighting.sun_direction[i] = r.read_f32();
    for (int i = 0; i < 3; i++) lighting.sun_ambience[i] = r.read_f32();
    for (int i = 0; i < 3; i++) lighting.sun_color[i] = r.read_f32();
    for (int i = 0; i < 3; i++) lighting.shadow_fill_color[i] = r.read_f32();
    for (int i = 0; i < 4; i++) lighting.specular_color[i] = r.read_f32();
    lighting.bloom = r.read_f32();
    for (int i = 0; i < 3; i++) lighting.fog_color[i] = r.read_f32();
    lighting.fog_start = r.read_f32();
    lighting.fog_end = r.read_f32();
    lighting.present = true;

    // -- Water --
    bool has_water = false;
    f32 water_elevation = 0.0f;
    f32 water_deep_elevation = 0.0f;
    f32 water_abyss_elevation = 0.0f;

    if (r.has_remaining(1)) {
        has_water = r.read_u8() != 0;
    }
    // The three heights are there in any case; on a dry map they are -10000.
    if (r.has_remaining(12)) {
        water_elevation = r.read_f32();
        water_deep_elevation = r.read_f32();
        water_abyss_elevation = r.read_f32();
    }

    // -- What there is in any case --
    ScmapData result;
    result.map_width = map_width;
    result.map_height = map_height;
    result.height_scale = height_scale;
    result.heightmap = std::move(heightmap);
    result.has_water = has_water;
    result.water_elevation = water_elevation;
    result.water_deep_elevation = water_deep_elevation;
    result.water_abyss_elevation = water_abyss_elevation;
    result.version_minor = version_minor;
    result.preview_dds = std::move(preview_dds);
    result.lighting = lighting;
    result.env_cubemaps = std::move(env_cubemaps);
    result.terrain_shader = std::move(terrain_shader);

    // -- On to the props --
    // If that fails there are none.
    if (!skip_to_props(r, version_minor, map_width, map_height, has_water, result)) {
        spdlog::warn("SCMAP: failed to skip to props section at offset {} "
                     "(remaining {} bytes) — props not loaded",
                     r.position(), r.remaining());
        return result;
    }

    // -- Props --
    if (!r.has_remaining(4)) {
        spdlog::warn("SCMAP: truncated before prop count");
        return result;
    }
    u32 prop_count = r.read_u32();
    // A string of at least one byte, and 60 bytes.
    if (!r.can_hold(prop_count, 61)) {
        spdlog::warn("SCMAP: prop count {} cannot fit in {} remaining bytes "
                     "— skipping", prop_count, r.remaining());
        return result;
    }

    result.props.reserve(prop_count);
    for (u32 i = 0; i < prop_count; i++) {
        if (!r.has_remaining(1)) { // at minimum need a cstring
            spdlog::warn("SCMAP: truncated at prop {}/{}", i, prop_count);
            break;
        }
        ScmapProp p;
        p.blueprint_path = r.read_cstring();
        if (!r.has_remaining(60)) { // 15 floats: pos(3) + rot(9) + scale(3)
            spdlog::warn("SCMAP: truncated at prop {}/{} data", i, prop_count);
            break;
        }
        p.px = r.read_f32(); p.py = r.read_f32(); p.pz = r.read_f32();
        for (int j = 0; j < 9; j++) p.rot[j] = r.read_f32();
        p.sx = r.read_f32(); p.sy = r.read_f32(); p.sz = r.read_f32();
        result.props.push_back(std::move(p));
    }

    // -- At the end of the file --
    // Every shipped map ends with its last prop, so anything left over shows that something was
    // read wrongly.
    result.trailing_bytes = static_cast<i64>(r.remaining());
    if (result.trailing_bytes != 0) {
        spdlog::warn("SCMAP: parse incomplete — {} bytes unread after {} props "
                     "(the prop list is the last section, so a correct walk "
                     "consumes the file exactly)",
                     result.trailing_bytes, result.props.size());
    }

    spdlog::info("SCMAP: parsed {} props ({} trailing bytes)",
                 result.props.size(), result.trailing_bytes);
    return result;
}

} // namespace osc::map
