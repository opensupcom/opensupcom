#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "map/decal_geometry.hpp"
#include "map/scmap_parser.hpp"
#include "renderer/camera.hpp"

#include <cstring>
#include <vector>

using Catch::Approx;
using namespace osc;

namespace {

class ScmapWriter {
public:
    void u8v(u8 value) { bytes.push_back(value); }
    void u16v(u16 value) {
        bytes.push_back(static_cast<u8>(value));
        bytes.push_back(static_cast<u8>(value >> 8));
    }
    void u32v(u32 value) {
        for (int byte = 0; byte < 4; ++byte)
            bytes.push_back(static_cast<u8>(value >> (byte * 8)));
    }
    void f32v(f32 value) {
        u32 bits;
        std::memcpy(&bits, &value, sizeof(bits));
        u32v(bits);
    }
    void cstr(const char* value) {
        while (*value) bytes.push_back(static_cast<u8>(*value++));
        bytes.push_back(0);
    }
    void sized(const char* value) {
        const auto size = static_cast<u32>(std::strlen(value));
        u32v(size);
        bytes.insert(bytes.end(), value, value + size);
    }
    void zeros(size_t count) { bytes.insert(bytes.end(), count, 0); }

    std::vector<u8> bytes;
};

void write_decal(ScmapWriter& out, u32 id, u32 type, f32 cutoff,
                 f32 near_cutoff, u32 remove_tick) {
    out.u32v(id);
    out.u32v(type);
    out.u32v(0); // serialized unknown
    out.sized(type == 2 ? "/fixture/normal.dds" : "/fixture/albedo.dds");
    out.sized("");
    out.f32v(8.0f); out.f32v(1.0f); out.f32v(6.0f); // scale
    out.f32v(20.0f); out.f32v(3.0f); out.f32v(24.0f); // position
    out.f32v(0.0f); out.f32v(0.25f); out.f32v(0.0f); // rotation
    out.f32v(cutoff);
    out.f32v(near_cutoff);
    out.u32v(remove_tick);
}

/// A whole map of version 56, made here, because no map of the game has groups of decals.
std::vector<u8> grouped_scmap() {
    constexpr u32 width = 4;
    constexpr u32 height = 4;
    ScmapWriter out;
    out.u8v('M'); out.u8v('a'); out.u8v('p'); out.u8v(0x1a);
    out.u32v(2); out.u32v(0); out.u32v(0);
    out.f32v(static_cast<f32>(width));
    out.f32v(static_cast<f32>(height));
    out.u32v(0); out.u16v(0);
    out.u32v(0); // preview
    out.u32v(56); out.u32v(width); out.u32v(height);
    out.f32v(1.0f / 128.0f);
    for (size_t sample = 0; sample < (width + 1) * (height + 1); ++sample)
        out.u16v(1280);
    out.u8v(0);
    out.cstr(""); out.cstr(""); out.cstr("");
    out.u32v(0); // environment cubemaps
    for (int field = 0; field < 23; ++field) out.f32v(0.0f);

    // The water's numbers are there on a dry map, too.
    out.u8v(0);
    out.f32v(-10000.0f); out.f32v(-10000.0f); out.f32v(-10000.0f);
    for (int field = 0; field < 20; ++field) out.f32v(0.0f);
    out.cstr(""); out.cstr("");
    for (int wave = 0; wave < 4; ++wave) out.f32v(0.0f);
    for (int wave = 0; wave < 4; ++wave) {
        out.f32v(0.0f); out.f32v(0.0f); out.cstr("");
    }
    out.u32v(0); // wave generators
    out.zeros(24); // v56 tileset block
    for (int layer = 0; layer < 10; ++layer) {
        out.cstr(""); out.f32v(10.0f);
    }
    for (int layer = 0; layer < 9; ++layer) {
        out.cstr(""); out.f32v(10.0f);
    }
    out.u32v(0); out.u32v(0);

    out.u32v(2);
    write_decal(out, 1001, 1, 250.0f, 0.0f, ~u32{0});
    write_decal(out, 1002, 2, 400.0f, 100.0f, 12345);

    out.u32v(2); // two non-vacuous groups
    out.u32v(77); out.cstr("roads"); out.u32v(2);
    out.u32v(1001); out.u32v(1002);
    out.u32v(88); out.cstr("empty"); out.u32v(0);

    out.u32v(0); out.u32v(0); out.u32v(0); // normal-map dimensions/count
    out.u32v(0); out.u32v(0); // blend DDS lengths
    out.u32v(1); out.u32v(0); // one water map, empty
    out.zeros((width / 2) * (height / 2) * 3); // water utility rasters
    out.zeros(width * height); // terrain-type raster
    out.u32v(0); // props; the last field in the file
    return out.bytes;
}

} // namespace

TEST_CASE("static decal LOD uses retail near/far half-range fades",
          "[map][decal]") {
    // Without a near limit it is all there up to half of the far one, and then fades.
    CHECK(map::static_decal_lod(100.0f, 0.0f, 49.0f).alpha == Approx(1.0f));
    CHECK(map::static_decal_lod(100.0f, 0.0f, 75.0f).alpha == Approx(0.5f));
    CHECK_FALSE(map::static_decal_lod(100.0f, 0.0f, 100.0f).visible);
    CHECK_FALSE(map::static_decal_lod(100.0f, 0.0f, 101.0f).visible);

    // With one it comes in from there, and still ends at the far one.
    CHECK_FALSE(map::static_decal_lod(100.0f, 40.0f, 20.0f).visible);
    CHECK(map::static_decal_lod(100.0f, 40.0f, 30.0f).alpha == Approx(0.5f));
    CHECK(map::static_decal_lod(100.0f, 40.0f, 40.0f).alpha == Approx(1.0f));
    CHECK(map::static_decal_lod(100.0f, 40.0f, 99.0f).visible);
    CHECK_FALSE(map::static_decal_lod(100.0f, 40.0f, 101.0f).visible);

    // A limit of 0 draws nothing and does not divide by it.
    CHECK_FALSE(map::static_decal_lod(0.0f, 0.0f, 0.0f).visible);
}

TEST_CASE("the LOD metric goes by view-plane depth, not radial XZ distance",
          "[renderer][camera][decal]") {
    renderer::Camera camera;
    camera.init(512.0f, 512.0f);
    camera.set_target(256.0f, 256.0f);
    camera.set_distance(200.0f);
    camera.set_yaw(0.0f);
    camera.set_pitch(0.8f);

    // The point looked at is as deep as the eye is far away.
    CHECK(camera.view_depth(256.0f, 0.0f, 256.0f) == Approx(camera.eye_distance()));
    // To the side the depth is the same.
    CHECK(camera.view_depth(306.0f, 0.0f, 256.0f) == Approx(camera.eye_distance()));
    // What LODs are compared to is how wide the view is there: the zoom.
    const auto plane = camera.lod_plane();
    CHECK(renderer::lod_metric(plane, 256.0f, 0.0f, 256.0f) == Approx(200.0f));
    CHECK(renderer::lod_metric(plane, 306.0f, 0.0f, 256.0f) == Approx(200.0f));
}

TEST_CASE("SCMAP retains decal groups and lifecycle fields",
          "[map][decal][scmap]") {
    const auto parsed = map::parse_scmap(grouped_scmap());
    REQUIRE(parsed.ok());
    const auto& map_data = parsed.value();
    CHECK(map_data.trailing_bytes == 0);

    REQUIRE(map_data.decals.size() == 2);
    CHECK(map_data.decals[0].cut_off_lod == Approx(250.0f));
    CHECK(map_data.decals[0].near_cut_off_lod == Approx(0.0f));
    CHECK(map_data.decals[0].remove_tick == ~u32{0});
    CHECK(map_data.decals[1].near_cut_off_lod == Approx(100.0f));
    CHECK(map_data.decals[1].remove_tick == 12345);

    REQUIRE(map_data.decal_groups.size() == 2);
    CHECK(map_data.decal_groups[0].group_id == 77);
    CHECK(map_data.decal_groups[0].name == "roads");
    CHECK(map_data.decal_groups[0].decal_ids ==
          std::vector<u32>{1001, 1002});
    CHECK(map_data.decal_groups[1].group_id == 88);
    CHECK(map_data.decal_groups[1].name == "empty");
    CHECK(map_data.decal_groups[1].decal_ids.empty());
}
