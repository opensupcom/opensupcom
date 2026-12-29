// The terrain programs, one pixel at a time on the GPU: which mask each technique reads, how
// the stratum normals are weighed, and the sun's glint.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "mesh_probe.hpp"

#include "renderer/terrain_mesh.hpp"
#include "renderer/terrain_technique.hpp"

#include <array>
#include <cmath>

using Catch::Approx;
using namespace osc;
using osc::renderer::TerrainTechnique;
using osc::test::GpuProbe;
using osc::test::Rgba;

namespace {

struct Ground {
    TerrainTechnique technique = TerrainTechnique::TTerrain;
    bool normals = false;       ///< the normal pass instead of the colour one
    Rgba mask0{0, 0, 0, 0}, mask1{0, 0, 0, 0};
    Rgba lower{0.2f, 0.2f, 0.2f, 0}; ///< stratum 0, albedo or normal map
    Rgba strata{0.8f, 0.8f, 0.8f, 0}; ///< every stratum above it
    Rgba target{0.5f, 1, 0.5f, 1}; ///< the normal pass's result: straight up
    std::array<f32, 3> eye{0, 10, 0};
    f32 tick = 0, ground_alpha = 0;
    Rgba specular{0, 0, 0, 0};
};

Rgba ground_pixel(GpuProbe& gpu, const Ground& ground) {
    using Kind = GpuProbe::Resource::Kind;
    using Resource = GpuProbe::Resource;
    std::array<f32, 64> scene{};
    scene[0] = scene[9] = scene[15] = 1.0f; // x -> clip x, z -> clip y
    // The pixel shows the middle of a level piece of ground 32 ogrids long.
    constexpr f32 AT = 15.3f;
    scene[12] = scene[13] = -AT;
    scene[14] = 0.5f;
    const auto vec4 = [&](size_t at, f32 x, f32 y, f32 z, f32 w) {
        scene[at] = x; scene[at + 1] = y; scene[at + 2] = z; scene[at + 3] = w;
    };
    vec4(16, AT + ground.eye[0], ground.eye[1], AT + ground.eye[2], ground.tick);
    vec4(20, 0, 1, 0, 1); // the sun is overhead, multiplier one
    vec4(24, 0.5f, 0.5f, 0.5f, 0);
    vec4(28, 0.1f, 0.1f, 0.1f, 0);
    vec4(52, ground.specular.r, ground.specular.g, ground.specular.b,
         ground.specular.a);
    std::array<f32, 20> light{};
    light[12] = light[13] = 5.0f; // outside the shadow map, which is lit
    light[15] = 1.0f;

    const auto image = [](u32 binding, Rgba texel) {
        return Resource{binding, Kind::Image, {texel}, {}};
    };
    GpuProbe::Set maps{image(0, ground.mask0), image(1, ground.mask1)};
    const u32 first = ground.normals ? 11 : 2;
    maps.push_back(image(first, ground.lower));
    for (u32 i = 1; i < 9; ++i) maps.push_back(image(first + i, ground.strata));
    if (!ground.normals) {
        maps.push_back(image(22, {0, 0, 0, 0}));
        maps.push_back(image(23, {0, 0, 0, 0}));
        maps.push_back(image(24, {0, 0, 0, 0}));
        maps.push_back(image(25, ground.target));
    }
    for (u32 binding : {26u, 27u, 28u})
        maps.push_back({binding, Kind::Sampler, {}, {}});

    const Resource scene_block{0, Kind::Uniform, {},
                               test::bytes_of(scene.data(), scene.size())};
    const auto texture = [](u32 binding) {
        return Resource{binding, Kind::Texture, {{0, 0, 0, 0}}, {}};
    };
    const u32 size[4] = {65, 65, 0, 0};
    std::vector<u8> heights = test::bytes_of(size, 4);
    heights.resize(16 + (65 * 65 + 1) / 2 * 4);
    const GpuProbe::Set level{{0, Kind::Storage, {}, heights},
                              {1, Kind::Storage, {}, std::vector<u8>(33 * 33 * 4)}};
    GpuProbe::Draw draw;
    if (ground.normals) {
        draw.vertex_glsl = renderer::shaders::terrain_normal_vert;
        draw.fragment_glsl = renderer::shaders::terrain_normal_frag;
        draw.sets = {maps, {scene_block}, level};
    } else {
        draw.vertex_glsl = renderer::shaders::terrain_vert;
        draw.fragment_glsl = renderer::shaders::terrain_frag;
        draw.sets = {maps,
                     {texture(0),
                      {1, Kind::Uniform, {}, test::bytes_of(light.data(), 20)},
                      texture(2), texture(3)},
                     {scene_block},
                     level};
    }
    draw.state.set_depth_test(false, false)
        .set_cull_mode(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE);
    const u32 piece[2] = {0, 2 | 2 << 4 | 2 << 8 | 2 << 12 | 2 << 16};
    draw.bindings = {renderer::TerrainMesh::binding()};
    draw.attributes = {renderer::TerrainMesh::attribute()};
    draw.vertex_buffers = {test::bytes_of(piece, 2)};
    draw.indices = renderer::GroundDetail::triangles();
    struct {
        f32 width, height;
        u32 technique;
        f32 ground_alpha;
        f32 scales[20];
    } push{64, 64, static_cast<u32>(ground.technique), ground.ground_alpha, {}};
    for (f32& scale : push.scales) scale = 4.0f;
    push.scales[10] = 0.0f; // no upper stratum
    draw.push = test::bytes_of(&push, 1);
    return gpu.pixel(draw);
}

} // namespace

TEST_CASE("only TTerrainXP has strata five to eight",
          "[renderer][shader][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    for (const bool normals : {false, true}) {
        for (const auto technique :
             {TerrainTechnique::TTerrain, TerrainTechnique::TTerrainXP,
              TerrainTechnique::TTerrainGlow}) {
            INFO("technique " << static_cast<int>(technique) << " normals "
                              << normals);
            Ground ground;
            ground.normals = normals;
            ground.technique = technique;
            const Rgba bare = ground_pixel(*gpu, ground);
            ground.mask1 = {1, 0, 0, 0};
            const f32 change = std::fabs(ground_pixel(*gpu, ground).r - bare.r);
            if (technique == TerrainTechnique::TTerrainXP)
                CHECK(change > 0.05f);
            else
                CHECK(change == 0.0f);
            ground.mask1 = {0, 0, 0, 0};
            ground.mask0 = {1, 0, 0, 0}; // all three have the first four
            CHECK(std::fabs(ground_pixel(*gpu, ground).r - bare.r) > 0.05f);
        }
    }
}

TEST_CASE("a stratum shapes the ground before it colours it",
          "[renderer][shader][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    for (const auto technique :
         {TerrainTechnique::TTerrain, TerrainTechnique::TTerrainXP}) {
        const auto change = [&](bool normals, f32 weight) {
            Ground ground;
            ground.technique = technique;
            ground.normals = normals;
            if (normals) {
                ground.lower = {0.5f, 0.5f, 1, 1};     // flat
                ground.strata = {0.9f, 0.5f, 0.8f, 1}; // leaning
            }
            const Rgba bare = ground_pixel(*gpu, ground);
            ground.mask0.g = weight;
            return std::fabs(ground_pixel(*gpu, ground).r - bare.r);
        };
        // The stored weight starts at zero for the normals and at a half for
        // the colours.
        CHECK(change(false, 0.4f) == Approx(0.0f).margin(1e-4));
        CHECK(change(true, 0.4f) > 0.05f);
        CHECK(change(false, 0.9f) > 0.05f);
        CHECK(change(true, 0.9f) > change(true, 0.4f));
    }
}

TEST_CASE("the ground glints where the sun mirrors into the eye",
          "[renderer][shader][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    for (const auto technique :
         {TerrainTechnique::TTerrain, TerrainTechnique::TTerrainXP}) {
        INFO("technique " << static_cast<int>(technique));
        const bool xp = technique == TerrainTechnique::TTerrainXP;
        const auto glint = [&](f32 albedo_alpha, std::array<f32, 3> eye) {
            Ground ground;
            ground.technique = technique;
            ground.eye = eye;
            ground.lower.a = albedo_alpha;
            const Rgba dull = ground_pixel(*gpu, ground);
            ground.specular = {0.5f, 0.25f, 0.25f, 1};
            const Rgba bright = ground_pixel(*gpu, ground);
            return Rgba{bright.r - dull.r, bright.g - dull.g, bright.b - dull.b,
                        bright.a - dull.a};
        };
        // The sun is overhead, and so is the mirror.
        const f32 shiny = xp ? 1.0f : 0.0f; // the alpha means opposite things
        const Rgba above = glint(shiny, {0, 50, 0});
        CHECK(above.r > 0.03f);
        CHECK(glint(shiny, {50, 10, 0}).r == Approx(0.0f).margin(1e-3));
        CHECK(glint(1.0f - shiny, {0, 50, 0}).r == Approx(0.0f).margin(1e-3));
        if (xp) {
            CHECK(above.r > above.g); // coloured
            CHECK(above.a == Approx(0.0f).margin(1e-4));
        } else {
            CHECK(above.r == Approx(above.g).margin(1e-3)); // scalar
            CHECK(above.a > 0.1f); // and it blooms
        }
    }
}

TEST_CASE("TTerrainGlow's second stratum glows through its alpha",
          "[renderer][shader][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    Ground ground;
    ground.technique = TerrainTechnique::TTerrainGlow;
    ground.strata.a = 0.6f;
    const f32 plain = ground_pixel(*gpu, ground).a;
    CHECK(plain > 0.0f);
    CHECK(plain < 0.05f);
    ground.mask0.g = 1.0f;
    CHECK(ground_pixel(*gpu, ground).a == Approx(plain + 0.6f).margin(0.01));
    ground.mask0 = {1, 0, 0, 0}; // the first stratum does not
    CHECK(ground_pixel(*gpu, ground).a == Approx(plain).margin(0.01));
}
