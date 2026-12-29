#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "map/decal_geometry.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace osc;

namespace {

map::Heightmap make_heightmap(u32 width, u32 height,
                              const std::vector<u16>& samples) {
    return map::Heightmap(width, height, 1.0f, samples);
}

map::DecalInfo test_decal() {
    map::DecalInfo d;
    d.decal_type = static_cast<u32>(map::StaticDecalType::Albedo);
    d.texture_path = "/env/test/albedo.dds";
    d.position_x = 1.0f;
    d.position_z = 1.0f;
    d.scale_x = 4.0f;
    d.scale_y = 1.0f;
    d.scale_z = 4.0f;
    return d;
}

} // namespace

TEST_CASE("Static decal types retain retail pass dispatch", "[map][decal]") {
    using map::StaticDecalPass;
    CHECK(map::static_decal_pass(0) == StaticDecalPass::None);
    CHECK(map::static_decal_pass(1) == StaticDecalPass::TerrainAlbedo);
    CHECK(map::static_decal_pass(2) == StaticDecalPass::TerrainNormals);
    CHECK(map::static_decal_pass(3) == StaticDecalPass::WaterMask);
    CHECK(map::static_decal_pass(4) == StaticDecalPass::WaterAlbedo);
    CHECK(map::static_decal_pass(5) == StaticDecalPass::WaterNormals);
    CHECK(map::static_decal_pass(6) == StaticDecalPass::Glow);
    CHECK(map::static_decal_pass(7) == StaticDecalPass::TerrainNormalsAlpha);
    CHECK(map::static_decal_pass(8) == StaticDecalPass::GlowMask);
    CHECK(map::static_decal_pass(99) == StaticDecalPass::None);
}

TEST_CASE("Static decal position anchors local zero rather than its centre",
          "[map][decal]") {
    const auto hm = make_heightmap(10, 10, std::vector<u16>(11 * 11, 0));
    auto d = test_decal();
    d.position_x = 3.0f;
    d.position_z = 4.0f;
    d.scale_x = 4.0f;
    d.scale_z = 2.0f;
    const auto is_at = [&](f32 x, f32 z, f32 u, f32 v) {
        const auto uv = map::decal_place(hm, d).at(x, z);
        CHECK(uv[0] == Catch::Approx(u).margin(1.0e-5f));
        CHECK(uv[1] == Catch::Approx(v).margin(1.0e-5f));
    };
    is_at(3, 4, 0, 0);
    is_at(7, 6, 1, 1);
    is_at(2, 3, -0.25f, -0.5f); // the ground goes on beside it
    const auto b = map::decal_place(hm, d).bounds;
    CHECK(b.min_x == 3);
    CHECK(b.max_x == 7);
    CHECK(b.min_z == 4);
    CHECK(b.max_z == 6);

    // At +90 degrees the local X axis points +Z and local Z points -X.
    d.position_x = 6.0f;
    d.position_z = 3.0f;
    d.rotation_y = 1.57079632679f;
    is_at(6, 3, 0, 0);
    is_at(4, 7, 1, 1);

    // Nothing to lie on, or no picture to lay.
    d.position_x = 40.0f;
    CHECK(map::decal_place(hm, d).empty());
    d.position_x = 6.0f;
    CHECK_FALSE(map::decal_place(hm, d).empty());
    d.scale_x = 0.0f;
    CHECK(map::decal_place(hm, d).empty());
}

// -- Decals made by scripts --
// Where they are and which picture they have.

TEST_CASE("CreateDecal shader-type names map to retail's decal type ids",
          "[map][decal]") {
    // Retail makes its nine kinds in this order, and the place in the list is the number (Moho
    // 0x105bc750).
    CHECK(map::static_decal_type_from_name("Albedo") == 1);
    CHECK(map::static_decal_type_from_name("Normals") == 2);
    CHECK(map::static_decal_type_from_name("Water Mask") == 3);
    CHECK(map::static_decal_type_from_name("Water Albedo") == 4);
    CHECK(map::static_decal_type_from_name("Water Normals") == 5);
    CHECK(map::static_decal_type_from_name("Glow") == 6);
    CHECK(map::static_decal_type_from_name("Alpha Normals") == 7);
    CHECK(map::static_decal_type_from_name("Glow Mask") == 8);
    // In any case. One that is unknown draws nothing.
    CHECK(map::static_decal_type_from_name("alpha normals") == 7);
    CHECK(map::static_decal_type_from_name("Undefined") == 0);
    CHECK(map::static_decal_type_from_name("") == 0);
    CHECK(map::static_decal_type_from_name("Tarmac") == 0);
    // 'Albedo' and 'Alpha Normals' are drawn in different passes.
    CHECK(map::static_decal_pass(map::static_decal_type_from_name("Albedo")) ==
          map::StaticDecalPass::TerrainAlbedo);
    CHECK(map::static_decal_pass(
              map::static_decal_type_from_name("Alpha Normals")) ==
          map::StaticDecalPass::TerrainNormalsAlpha);
}

TEST_CASE("Runtime decal textures resolve through retail's env prefixes",
          "[map][decal]") {
    // A bare name, as UEB0101 has it, gets its folder and ending (exe 0x0087e33a).
    CHECK(map::resolve_runtime_decal_texture("Tarmacs/Tar12x_01_albedo", false)
          == "/env/common/decals/Tarmacs/Tar12x_01_albedo.dds");
    CHECK(map::resolve_runtime_decal_texture("scorch_001_albedo", true)
          == "/env/common/splats/scorch_001_albedo.dds");
    // One that begins with a slash is taken as it is (exe 0x0087e329).
    CHECK(map::resolve_runtime_decal_texture("/env/Evergreen/decals/x.dds",
                                             false)
          == "/env/Evergreen/decals/x.dds");
    CHECK(map::resolve_runtime_decal_texture("", false).empty());
    CHECK(map::resolve_runtime_decal_texture("", true).empty());
}

TEST_CASE("A runtime decal's footprint is centred on its authored position",
          "[map][decal]") {
    // The script hands over the middle of the building, and the decal is kept by its corner
    // (exe 0x00673f6f).
    constexpr f32 cx = 40.0f, cz = 24.0f, w = 12.8f, l = 12.8f;
    for (f32 rotation : {0.0f, 1.5707963f, 3.1415927f, 0.7853982f}) {
        const auto info =
            map::runtime_decal_footprint(cx, 7.0f, cz, rotation, w, l);
        const f32 c = std::cos(rotation), s = std::sin(rotation);
        // The corner and half of both sides give the middle again.
        const f32 back_x = info.position_x + 0.5f * (w * c - l * s);
        const f32 back_z = info.position_z + 0.5f * (w * s + l * c);
        CHECK(back_x == Catch::Approx(cx).margin(1e-3));
        CHECK(back_z == Catch::Approx(cz).margin(1e-3));
        CHECK(info.scale_x == Catch::Approx(w));
        CHECK(info.scale_z == Catch::Approx(l));
        CHECK(info.rotation_y == Catch::Approx(rotation));
    }

    // The ground under it is round the building, too.
    std::vector<u16> heights(65 * 65, 0);
    auto hm = make_heightmap(64, 64, heights);
    auto info = map::runtime_decal_footprint(cx, 0.0f, cz, 0.0f, w, l);
    info.decal_type = static_cast<u32>(map::StaticDecalType::Albedo);
    const auto place = map::decal_place(hm, info);
    REQUIRE_FALSE(place.empty());
    const f32 lo_x = static_cast<f32>(place.bounds.min_x);
    const f32 hi_x = static_cast<f32>(place.bounds.max_x);
    const f32 lo_z = static_cast<f32>(place.bounds.min_z);
    const f32 hi_z = static_cast<f32>(place.bounds.max_z);
    CHECK(lo_x < cx);
    CHECK(hi_x > cx);
    CHECK(lo_z < cz);
    CHECK(hi_z > cz);
    // By whole heights of the map, so within one of them.
    CHECK(0.5f * (lo_x + hi_x) == Catch::Approx(cx).margin(1.0));
    CHECK(0.5f * (lo_z + hi_z) == Catch::Approx(cz).margin(1.0));
}
