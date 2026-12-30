#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "renderer/bloom.hpp"
#include "map/heightmap.hpp"
#include "map/pathfinder.hpp"
#include "map/pathfinding_grid.hpp"
#include "map/terrain.hpp"
#include "map/scmap_parser.hpp"

#include <bit>
#include <cmath>

using namespace osc;
using namespace osc::map;
using Catch::Matchers::WithinAbs;

// -- The heights --

TEST_CASE("Heightmap grid point queries", "[map]") {
    // 2x2 ogrids have 3x3 heights.
    std::vector<u16> data = {100, 200, 300, 400, 500, 600, 700, 800, 900};
    f32 scale = 1.0f; // 1:1 for easy math

    Heightmap hm(2, 2, scale, data);

    REQUIRE(hm.map_width() == 2);
    REQUIRE(hm.map_height() == 2);
    REQUIRE(hm.grid_width() == 3);
    REQUIRE(hm.grid_height() == 3);

    CHECK_THAT(hm.get_height(0, 0), WithinAbs(100.0, 0.01));
    CHECK_THAT(hm.get_height(1, 0), WithinAbs(200.0, 0.01));
    CHECK_THAT(hm.get_height(2, 0), WithinAbs(300.0, 0.01));
    CHECK_THAT(hm.get_height(0, 1), WithinAbs(400.0, 0.01));
    CHECK_THAT(hm.get_height(1, 1), WithinAbs(500.0, 0.01));
    CHECK_THAT(hm.get_height(2, 2), WithinAbs(900.0, 0.01));
}

TEST_CASE("Heightmap bilinear interpolation", "[map]") {
    // A tenth of what is stored.
    std::vector<u16> data = {0, 100, 0, 0, 100, 0, 0, 0, 0};
    f32 scale = 0.1f;

    Heightmap hm(2, 2, scale, data);

    // 100 * 0.1
    CHECK_THAT(hm.get_height(1, 0), WithinAbs(10.0, 0.01));

    // between 0 and 10
    CHECK_THAT(hm.get_height(0.5f, 0), WithinAbs(5.0, 0.01));

    // between 10 and 10
    CHECK_THAT(hm.get_height(1, 0.5f), WithinAbs(10.0, 0.01));

    // in the middle of the first square
    CHECK_THAT(hm.get_height(0.5f, 0.5f), WithinAbs(5.0, 0.01));
}

TEST_CASE("Heightmap clamps out-of-range coordinates", "[map]") {
    std::vector<u16> data = {10, 20, 30, 40};
    Heightmap hm(1, 1, 1.0f, data); // 1x1 map → 2x2 grid

    // Outside it is the nearest corner: 10,
    CHECK_THAT(hm.get_height(-5.0f, -5.0f), WithinAbs(10.0, 0.01));

    // and 40.
    CHECK_THAT(hm.get_height(10.0f, 10.0f), WithinAbs(40.0, 0.01));
}

TEST_CASE("Heightmap with real-world scale", "[map]") {
    // As in the game's maps.
    f32 scale = 1.0f / 128.0f;
    std::vector<u16> data = {0, 0, 0, 3200, 0, 0, 0, 0, 0};
    Heightmap hm(2, 2, scale, data);

    // 3200 / 128
    CHECK_THAT(hm.get_height(0, 1), WithinAbs(25.0, 0.01));
}

// -- Levelling --
// As in retail (exe 0x007524e0, 0x00477e10): both ends belong to it, but never the last row of
// the map, and the height is cut off and not rounded.
TEST_CASE("Heightmap flatten_rect matches the retail write loop",
          "[map]") {
    const f32 scale = 1.0f / 128.0f;
    // One higher with each column.
    auto make = [&] {
        std::vector<u16> data(81);
        for (u32 gz = 0; gz < 9; ++gz)
            for (u32 gx = 0; gx < 9; ++gx)
                data[gz * 9 + gx] = static_cast<u16>(gx * 128);
        return Heightmap(8, 8, scale, std::move(data));
    };

    SECTION("vertex range is inclusive, outside is bit-untouched") {
        auto hm = make();
        CHECK(hm.revision() == 0);
        // Heights 2 to 7 both ways.
        REQUIRE(hm.flatten_rect(2, 2, 7, 7, 3.0f));
        CHECK(hm.revision() == 1);
        CHECK_THAT(hm.get_height_at_grid(2, 2), WithinAbs(3.0, 1e-6));
        CHECK_THAT(hm.get_height_at_grid(5, 5), WithinAbs(3.0, 1e-6));
        CHECK_THAT(hm.get_height_at_grid(7, 7), WithinAbs(3.0, 1e-6));
        // their neighbours stay
        CHECK_THAT(hm.get_height_at_grid(8, 7), WithinAbs(8.0, 1e-6));
        CHECK_THAT(hm.get_height_at_grid(1, 2), WithinAbs(1.0, 1e-6));
        CHECK_THAT(hm.get_height_at_grid(8, 8), WithinAbs(8.0, 1e-6));
    }

    SECTION("the outermost vertex ring is never written") {
        auto hm = make();
        // The last row stays, whatever is asked for.
        REQUIRE(hm.flatten_rect(4, 4, 8, 8, 2.0f));
        CHECK_THAT(hm.get_height_at_grid(7, 7), WithinAbs(2.0, 1e-6));
        CHECK_THAT(hm.get_height_at_grid(8, 8), WithinAbs(8.0, 1e-6));
    }

    SECTION("quantization truncates; negative clamps to zero") {
        auto hm = make();
        // 384.9 is cut to 384, which is 3.0.
        REQUIRE(hm.flatten_rect(0, 0, 0, 0, 384.9f / 128.0f));
        CHECK_THAT(hm.get_height_at_grid(0, 0), WithinAbs(3.0, 1e-6));
        REQUIRE(hm.flatten_rect(1, 0, 1, 0, -5.0f));
        CHECK_THAT(hm.get_height_at_grid(1, 0), WithinAbs(0.0, 1e-6));
    }

    SECTION("fully outside returns false and writes nothing") {
        auto hm = make();
        CHECK(!hm.flatten_rect(20, 20, 25, 25, 1.0f));
        CHECK(hm.revision() == 0);
        CHECK_THAT(hm.get_height_at_grid(4, 4), WithinAbs(4.0, 1e-6));
    }
}

TEST_CASE("levelled ground can be walked on at once, and only that", "[map]") {
    const f32 scale = 1.0f / 128.0f;
    // Steep: one higher with each column.
    std::vector<u16> data(17 * 17);
    for (u32 gz = 0; gz < 17; ++gz)
        for (u32 gx = 0; gx < 17; ++gx)
            data[gz * 17 + gx] = static_cast<u16>(gx * 128);
    Terrain terrain(Heightmap(16, 16, scale, std::move(data)), 0.0f, false);
    PathfindingGrid grid(terrain);
    Pathfinder paths(grid, PathBudgets::retail(), /*warm=*/true);
    Footprint tank;
    tank.caps = kLayerLand;
    tank.max_slope = 0.75f;
    REQUIRE_FALSE(grid.may_stand(tank, {9, 9}));
    REQUIRE_FALSE(paths.reach(tank, {9, 9}, {11, 11}, {}).found);

    // Heights 8 to 12 are level: one can stand between them, and not across the edge.
    REQUIRE(terrain.flatten_rect(8, 8, 12, 12, 5.0f));
    paths.changed({7, 7, 13, 13});
    CHECK(grid.may_stand(tank, {9, 9}));
    CHECK(paths.reach(tank, {9, 9}, {11, 11}, {}).found);
    CHECK(grid.site_cell(4, 4) == CellPassability::Passable);
    CHECK_FALSE(grid.may_stand(tank, {12, 9}));
    CHECK_FALSE(grid.may_stand(tank, {2, 9}));
    CHECK(grid.site_cell(1, 4) == CellPassability::Impassable);
}

// -- Reading a map --

namespace {
/// A small map, made here.
std::vector<u8> build_test_scmap(u32 map_w, u32 map_h, f32 height_scale,
                                  const std::vector<u16>& heights,
                                  bool has_water = false,
                                  f32 water_elev = 0.0f) {
    std::vector<u8> buf;
    auto write_u8 = [&](u8 v) { buf.push_back(v); };
    auto write_i16 = [&](i16 v) {
        buf.push_back(static_cast<u8>(v & 0xFF));
        buf.push_back(static_cast<u8>((v >> 8) & 0xFF));
    };
    auto write_i32 = [&](i32 v) {
        u32 uv;
        std::memcpy(&uv, &v, 4);
        buf.push_back(static_cast<u8>(uv & 0xFF));
        buf.push_back(static_cast<u8>((uv >> 8) & 0xFF));
        buf.push_back(static_cast<u8>((uv >> 16) & 0xFF));
        buf.push_back(static_cast<u8>((uv >> 24) & 0xFF));
    };
    auto write_f32 = [&](f32 v) {
        u32 uv;
        std::memcpy(&uv, &v, 4);
        write_i32(static_cast<i32>(uv));
    };
    auto write_cstring = [&](const char* s) {
        while (*s) buf.push_back(static_cast<u8>(*s++));
        buf.push_back(0);
    };

    buf.push_back('M'); buf.push_back('a'); buf.push_back('p'); buf.push_back(0x1a);

    write_i32(2);

    write_i32(0);
    write_i32(0);

    write_f32(static_cast<f32>(map_w));
    write_f32(static_cast<f32>(map_h));

    write_i32(0);
    write_i16(0);

    write_i32(0);

    write_i32(56);

    write_i32(static_cast<i32>(map_w));
    write_i32(static_cast<i32>(map_h));

    write_f32(height_scale);

    for (auto h : heights) {
        write_i16(h);
    }

    write_u8(0);            // unknown flag byte
    write_cstring("");      // terrain shader
    write_cstring("");      // background texture
    write_cstring("");      // sky cubemap
    write_i32(0);           // env cubemap count (none)

    // The light: multiplier, sunDir, ambience, sunColor, shadowFill, specular (4), bloom,
    // fogColor (3), fogStart, fogEnd. Each another number, to see that none is in the wrong
    // place.
    const f32 lighting_vals[23] = {
        1.25f,                        // lighting_multiplier
        0.5f, 0.6f, 0.62f,            // sun_direction
        0.01f, 0.02f, 0.03f,          // sun_ambience
        1.1f, 1.2f, 1.3f,             // sun_color
        0.21f, 0.22f, 0.23f,          // shadow_fill_color
        0.31f, 0.32f, 0.33f, 0.34f,   // specular_color
        0.05f,                        // bloom
        0.41f, 0.42f, 0.43f,          // fog_color
        10.0f,                        // fog_start
        640.0f,                       // fog_end
    };
    for (f32 v : lighting_vals) {
        write_f32(v);
    }

    write_u8(has_water ? 1 : 0);
    if (has_water) {
        write_f32(water_elev);
        write_f32(water_elev - 5.0f); // deep
        write_f32(water_elev - 10.0f); // abyss

        // The same for the water.
        const f32 water_vals[20] = {
            0.1f, 0.2f, 0.3f,   // surfaceColor
            0.05f, 0.25f,       // colorLerpMin/Max
            0.015f,             // refraction
            0.11f, 1.6f,        // fresnelBias/Power
            0.55f, 0.66f,       // reflectionUnit/Sky
            77.0f, 3.3f,        // sunShininess/Strength
            0.09f, -0.9f, 0.21f, // sunDirection
            0.8f, 0.7f, 0.6f,   // sunColor
            2.2f,               // reflectionSun
            0.17f,              // sunGlow
        };
        for (f32 v : water_vals) write_f32(v);
        write_cstring("/textures/engine/waterCubemap.dds");
        write_cstring("/textures/engine/waterramp_test.dds");
        write_f32(0.01f); write_f32(0.02f); write_f32(0.03f); write_f32(0.04f);
        for (int i = 0; i < 4; i++) {
            write_f32(0.1f * (i + 1));
            write_f32(0.2f * (i + 1));
            write_cstring("/textures/engine/waves.dds");
        }
    }

    return buf;
}
} // namespace

TEST_CASE("SCMAP parser extracts heightmap", "[map]") {
    // 4x4 ogrids have 25 heights.
    u32 w = 4, h = 4;
    std::vector<u16> heights;
    for (u32 z = 0; z <= h; z++) {
        for (u32 x = 0; x <= w; x++) {
            heights.push_back(static_cast<i16>((z * (w + 1) + x) * 100));
        }
    }

    auto scmap = build_test_scmap(w, h, 1.0f / 128.0f, heights);
    auto result = parse_scmap(scmap);

    REQUIRE(result.ok());
    auto& data = result.value();
    CHECK(data.map_width == 4);
    CHECK(data.map_height == 4);
    CHECK(data.heightmap.size() == 25);
    CHECK(data.height_scale == 1.0f / 128.0f);
    CHECK(data.version_minor == 56);

    CHECK(data.heightmap[0] == 0);
    // (4*5+4)*100
    CHECK(data.heightmap[24] == 2400);
}

TEST_CASE("SCMAP parser extracts water data", "[map]") {
    u32 w = 2, h = 2;
    std::vector<u16> heights(9, 100);

    auto scmap = build_test_scmap(w, h, 1.0f, heights, true, 25.0f);
    auto result = parse_scmap(scmap);

    REQUIRE(result.ok());
    auto& data = result.value();
    CHECK(data.has_water == true);
    CHECK_THAT(data.water_elevation, WithinAbs(25.0, 0.01));
}

TEST_CASE("SCMAP parser extracts lighting constants", "[map]") {
    u32 w = 2, h = 2;
    std::vector<u16> heights(9, 100);

    auto scmap = build_test_scmap(w, h, 1.0f, heights);
    auto result = parse_scmap(scmap);

    REQUIRE(result.ok());
    auto& L = result.value().lighting;
    REQUIRE(L.present);
    CHECK_THAT(L.lighting_multiplier, WithinAbs(1.25, 0.001));
    CHECK_THAT(L.sun_direction[0], WithinAbs(0.5, 0.001));
    CHECK_THAT(L.sun_direction[1], WithinAbs(0.6, 0.001));
    CHECK_THAT(L.sun_direction[2], WithinAbs(0.62, 0.001));
    CHECK_THAT(L.sun_ambience[0], WithinAbs(0.01, 0.001));
    CHECK_THAT(L.sun_ambience[2], WithinAbs(0.03, 0.001));
    CHECK_THAT(L.sun_color[0], WithinAbs(1.1, 0.001));
    CHECK_THAT(L.sun_color[1], WithinAbs(1.2, 0.001));
    CHECK_THAT(L.sun_color[2], WithinAbs(1.3, 0.001));
    CHECK_THAT(L.shadow_fill_color[0], WithinAbs(0.21, 0.001));
    CHECK_THAT(L.shadow_fill_color[2], WithinAbs(0.23, 0.001));
    CHECK_THAT(L.specular_color[0], WithinAbs(0.31, 0.001));
    CHECK_THAT(L.specular_color[3], WithinAbs(0.34, 0.001));
    CHECK_THAT(L.bloom, WithinAbs(0.05, 0.001));
    // The map says how much everything glows. One without that block gets the engine's own
    // number.
    CHECK(osc::renderer::bloom_settings(L).glow_copy_add == L.bloom);
    CHECK_THAT(osc::renderer::bloom_settings({}).glow_copy_add,
               WithinAbs(0.08, 0.001));
    CHECK_THAT(L.fog_color[0], WithinAbs(0.41, 0.001));
    CHECK_THAT(L.fog_color[2], WithinAbs(0.43, 0.001));
    CHECK_THAT(L.fog_start, WithinAbs(10.0, 0.001));
    CHECK_THAT(L.fog_end, WithinAbs(640.0, 0.001));
}

TEST_CASE("SCMAP parser extracts water properties", "[map]") {
    u32 w = 2, h = 2;
    std::vector<u16> heights(9, 100);

    auto scmap = build_test_scmap(w, h, 1.0f, heights, true, 25.0f);
    auto result = parse_scmap(scmap);

    REQUIRE(result.ok());
    auto& wp = result.value().water_props;
    REQUIRE(wp.present);
    CHECK_THAT(wp.surface_color[0], WithinAbs(0.1, 0.001));
    CHECK_THAT(wp.surface_color[1], WithinAbs(0.2, 0.001));
    CHECK_THAT(wp.surface_color[2], WithinAbs(0.3, 0.001));
    CHECK_THAT(wp.color_lerp_min, WithinAbs(0.05, 0.001));
    CHECK_THAT(wp.color_lerp_max, WithinAbs(0.25, 0.001));
    CHECK_THAT(wp.refraction, WithinAbs(0.015, 0.001));
    CHECK_THAT(wp.fresnel_bias, WithinAbs(0.11, 0.001));
    CHECK_THAT(wp.fresnel_power, WithinAbs(1.6, 0.001));
    CHECK_THAT(wp.reflection_unit, WithinAbs(0.55, 0.001));
    CHECK_THAT(wp.reflection_sky, WithinAbs(0.66, 0.001));
    CHECK_THAT(wp.sun_shininess, WithinAbs(77.0, 0.01));
    CHECK_THAT(wp.sun_strength, WithinAbs(3.3, 0.001));
    CHECK_THAT(wp.sun_direction[0], WithinAbs(0.09, 0.001));
    CHECK_THAT(wp.sun_direction[1], WithinAbs(-0.9, 0.001));
    CHECK_THAT(wp.sun_direction[2], WithinAbs(0.21, 0.001));
    CHECK_THAT(wp.sun_color[0], WithinAbs(0.8, 0.001));
    CHECK_THAT(wp.sun_color[2], WithinAbs(0.6, 0.001));
    CHECK_THAT(wp.reflection_sun, WithinAbs(2.2, 0.001));
    CHECK_THAT(wp.sun_glow, WithinAbs(0.17, 0.001));
    CHECK(wp.cubemap_path == "/textures/engine/waterCubemap.dds");
    CHECK(wp.ramp_path == "/textures/engine/waterramp_test.dds");
    CHECK_THAT(wp.surface_elevation, WithinAbs(25.0, 0.01));
    CHECK_THAT(wp.deep_elevation, WithinAbs(20.0, 0.01));
    CHECK_THAT(wp.abyss_elevation, WithinAbs(15.0, 0.01));
    CHECK_THAT(wp.wave_frequencies[0], WithinAbs(0.01, 0.001));
    CHECK_THAT(wp.wave_frequencies[3], WithinAbs(0.04, 0.001));
    CHECK_THAT(wp.wave_textures[2].scale_x, WithinAbs(0.3, 0.001));
    CHECK_THAT(wp.wave_textures[2].scale_y, WithinAbs(0.6, 0.001));
    CHECK(wp.wave_textures[0].path == "/textures/engine/waves.dds");
}

namespace {
/// A whole map of 2x2 in each version, as retail reads it (Moho 0x10462fb0), with something in
/// every part, so that a reader that loses its place cannot end on the last byte.
std::vector<u8> whole_scmap(i32 version) {
    std::vector<u8> out;
    const auto zeros = [&](size_t n) { out.insert(out.end(), n, u8{0}); };
    const auto word = [&](u32 v) {
        for (int i = 0; i < 4; i++) out.push_back(static_cast<u8>(v >> (8 * i)));
    };
    const auto text = [&](const std::string& s) {
        out.insert(out.end(), s.begin(), s.end());
        out.push_back(0);
    };
    const auto blob = [&](const std::string& s) {
        word(static_cast<u32>(s.size()));
        out.insert(out.end(), s.begin(), s.end());
    };
    for (const u8 c : {u8{'M'}, u8{'a'}, u8{'p'}, u8{0x1a}}) out.push_back(c);
    word(2); zeros(4 + 4 + 4 + 4 + 4 + 2);
    word(0);                                       // preview
    word(static_cast<u32>(version)); word(2); word(2); word(0x3C000000);
    zeros(9 * 2);                                  // heights
    if (version >= 54) out.push_back(0);
    text("TTerrain"); text("background"); text("sky");
    if (version >= 55) { word(1); text("<default>"); }
    text("env.dds");
    zeros(23 * 4);                                 // light
    zeros(1 + 12 + 80); text("cube"); text("ramp"); // water
    zeros(16);
    for (int i = 0; i < 4; i++) { zeros(8); text("waves"); }
    word(1); text("wave"); text("ramp"); zeros(68); // one wave generator
    if (version >= 56) zeros(24);
    if (version >= 57) zeros(4);
    if (version >= 54) {
        for (int i = 0; i < 10; i++) { text("albedo" + std::to_string(i)); word(0); }
        for (int i = 0; i < 9; i++) { text("normal" + std::to_string(i)); word(0); }
    } else {
        text("tileset"); word(6);
        for (const int i : {0, 1, 2, 3, 4, 9}) {
            text("albedo" + std::to_string(i)); text("normal" + std::to_string(i));
            zeros(8);
        }
    }
    zeros(8);
    word(0); word(0);                              // decals, groups
    zeros(8); word(1); blob("normal map");
    if (version >= 54) { blob("mask a"); blob("mask b"); }
    else { word(2); blob("mask a"); blob("left over"); }
    word(1); blob("water map");
    zeros(3);                                      // foam, flatness, depth
    for (u8 code = 1; code <= 4; code++) out.push_back(code); // terrain types
    if (version < 53) { text("one"); text("two"); }
    if (version >= 58) {                           // the sky, with every number another one
        f32 last = 0;
        const auto number = [&](int count) {
            while (count-- > 0) word(std::bit_cast<u32>(last += 1));
        };
        number(6); word(20); word(7); number(8); text("decal"); text("glow"); word(1); number(10);
        text("a"); text("b"); text("c"); number(4);
        text("cirrus"); word(4); number(20);
    }
    if (version >= 59) {                           // decals of the contour map
        word(1); text("batch"); word(1); zeros(36);
    }
    word(1); text("/env/prop.bp"); zeros(60);
    return out;
}
} // namespace

TEST_CASE("SCMAP: every version the game reads is read to its last byte",
          "[map][scmap]") {
    for (i32 version = 51; version <= 60; version++) {
        INFO("version " << version);
        const auto map = parse_scmap(whole_scmap(version));
        REQUIRE(map);
        const auto& m = map.value();
        CHECK(m.trailing_bytes == 0);
        REQUIRE(m.props.size() == 1);
        CHECK(m.props[0].blueprint_path == "/env/prop.bp");
        CHECK(m.terrain_types == std::vector<u8>{1, 2, 3, 4});
        REQUIRE(m.env_cubemaps.size() == 1);
        CHECK(m.env_cubemaps[0].first == "<default>");
        CHECK(m.env_cubemaps[0].second == "env.dds");
        REQUIRE(m.strata.size() == 10);
        CHECK(m.strata[3].normal_path == "normal3");
        CHECK(m.strata[9].albedo_path == "albedo9");
        CHECK(std::string(m.blend_dds_0.begin(), m.blend_dds_0.end()) == "mask a");
        // Before 54 there is one mask, and it is used twice.
        CHECK(std::string(m.blend_dds_1.begin(), m.blend_dds_1.end()) ==
              (version >= 54 ? "mask b" : "mask a"));

        const auto& sky = m.sky;
        if (version >= 58) {
            CHECK(sky.center == std::array<f32, 3>{1, 2, 3});
            CHECK((sky.base == 4 && sky.radius == 5 && sky.angle == 6 && sky.columns == 20 && sky.rows == 7));
            CHECK(sky.height == 7);
            CHECK(sky.horizon == std::array<f32, 3>{8, 9, 10});
            CHECK(sky.zenith == std::array<f32, 3>{11, 12, 13});
            CHECK((sky.planet_glow == 14 && sky.planet_picture == "decal" && sky.planet_glow_picture == "glow"));
            REQUIRE(sky.planets.size() == 1);
            CHECK((sky.planets[0].position[0] == 15 && sky.planets[0].turn == 18 && sky.planets[0].part[1] == 24));
            CHECK((sky.cloud_strength == 25 && sky.cloud_color[2] == 28 && sky.cloud_picture == "cirrus"));
            CHECK((sky.clouds[0].frequency[0] == 29 && sky.clouds[3].direction[1] == 48));
        } else {
            // The original's own, over all of the map.
            CHECK(sky.center == std::array<f32, 3>{1, 0, 1});
            CHECK_THAT(sky.radius * std::cos(sky.angle), WithinAbs(std::sqrt(2.0), 0.001));
            CHECK((sky.planets.empty() && !sky.cloud_picture.empty()));
        }
    }
    CHECK_FALSE(parse_scmap(whole_scmap(50)));
}

TEST_CASE("SCMAP parser rejects invalid magic", "[map]") {
    std::vector<u8> bad_data = {'N', 'O', 'T', 'M'};
    bad_data.resize(100, 0);
    auto result = parse_scmap(bad_data);
    REQUIRE_FALSE(result.ok());
}

TEST_CASE("SCMAP parser rejects truncated file", "[map]") {
    std::vector<u8> tiny = {'M', 'a', 'p', 0x1a};
    auto result = parse_scmap(tiny);
    REQUIRE_FALSE(result.ok());
}

// -- Ground and water --

TEST_CASE("Terrain height queries with water", "[map]") {
    // The ground at 10, the water at 20.
    std::vector<u16> data(9, 1280); // 1280 * (1/128) = 10.0
    Heightmap hm(2, 2, 1.0f / 128.0f, data);
    Terrain terrain(std::move(hm), 20.0f, true);

    CHECK(terrain.map_width() == 2);
    CHECK(terrain.map_height() == 2);
    CHECK(terrain.has_water() == true);
    CHECK_THAT(terrain.water_elevation(), WithinAbs(20.0, 0.01));

    // The surface is the water's.
    CHECK_THAT(terrain.get_terrain_height(1, 1), WithinAbs(10.0, 0.01));
    CHECK_THAT(terrain.get_surface_height(1, 1), WithinAbs(20.0, 0.01));
}

TEST_CASE("Terrain height queries above water", "[map]") {
    // The ground at 30.
    std::vector<u16> data(9, 3840); // 3840 * (1/128) = 30.0
    Heightmap hm(2, 2, 1.0f / 128.0f, data);
    Terrain terrain(std::move(hm), 20.0f, true);

    CHECK_THAT(terrain.get_terrain_height(1, 1), WithinAbs(30.0, 0.01));
    CHECK_THAT(terrain.get_surface_height(1, 1), WithinAbs(30.0, 0.01));
}

TEST_CASE("Terrain without water", "[map]") {
    std::vector<u16> data(9, 2560); // 2560 * (1/128) = 20.0
    Heightmap hm(2, 2, 1.0f / 128.0f, data);
    Terrain terrain(std::move(hm), 0.0f);

    CHECK(terrain.has_water() == false);
    CHECK_THAT(terrain.get_terrain_height(1, 1), WithinAbs(20.0, 0.01));
    CHECK_THAT(terrain.get_surface_height(1, 1), WithinAbs(20.0, 0.01));
}
